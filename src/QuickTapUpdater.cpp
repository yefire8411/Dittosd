#include "stdafx.h"
#include "CP_Main.h"
#include "QuickTapUpdater.h"
#include <winhttp.h>
#include <shellapi.h>
#include <string>
#include <vector>

#pragma comment(lib, "winhttp.lib")
#pragma comment(lib, "version.lib")

static volatile LONG s_updateCheckInProgress = 0;

bool CQuickTapUpdater::IsRunningAsAdmin()
{
	BOOL isAdmin = FALSE;
	PSID adminGroup = NULL;
	SID_IDENTIFIER_AUTHORITY ntAuthority = SECURITY_NT_AUTHORITY;
	if (::AllocateAndInitializeSid(&ntAuthority, 2,
		SECURITY_BUILTIN_DOMAIN_RID, DOMAIN_ALIAS_RID_ADMINS,
		0, 0, 0, 0, 0, 0, &adminGroup))
	{
		::CheckTokenMembership(NULL, adminGroup, &isAdmin);
		::FreeSid(adminGroup);
	}
	return isAdmin != FALSE;
}

bool CQuickTapUpdater::RestartAsAdmin(HWND mainHwnd)
{
	TCHAR exePath[MAX_PATH] = {};
	if (::GetModuleFileName(NULL, exePath, MAX_PATH) == 0)
		return false;

	SHELLEXECUTEINFO sei = {};
	sei.cbSize = sizeof(sei);
	sei.lpVerb = _T("runas");
	sei.lpFile = exePath;
	sei.nShow = SW_SHOWNORMAL;

	if (::ShellExecuteEx(&sei))
	{
		if (mainHwnd != NULL && ::IsWindow(mainHwnd))
		{
			::PostMessage(mainHwnd, WM_CLOSE, 0, 0);
		}
		return true;
	}
	return false;
}

bool CQuickTapUpdater::SetAdminAutoStart(bool enable)
{
	TCHAR exePath[MAX_PATH] = {};
	if (::GetModuleFileName(NULL, exePath, MAX_PATH) == 0)
		return false;

	CString params;
	if (enable)
	{
		params.Format(_T("/Create /TN \"DittosdAdminAutoStart\" /SC ONLOGON /RL HIGHEST /TR \"\\\"%s\\\"\" /F"), exePath);
	}
	else
	{
		params = _T("/Delete /TN \"DittosdAdminAutoStart\" /F");
	}

	SHELLEXECUTEINFO sei = {};
	sei.cbSize = sizeof(sei);
	sei.fMask = SEE_MASK_NOCLOSEPROCESS;
	sei.lpVerb = IsRunningAsAdmin() ? _T("open") : _T("runas");
	sei.lpFile = _T("schtasks.exe");
	sei.lpParameters = params;
	sei.nShow = SW_HIDE;

	if (!::ShellExecuteEx(&sei))
		return false;

	DWORD exitCode = 1;
	if (sei.hProcess != NULL)
	{
		::WaitForSingleObject(sei.hProcess, 15000);
		::GetExitCodeProcess(sei.hProcess, &exitCode);
		::CloseHandle(sei.hProcess);
	}

	if (exitCode == 0)
	{
		CGetSetOptions::SetQuickTapAdminAutoStart(enable ? TRUE : FALSE);
		if (enable)
		{
			// Remove standard HKCU Run entry to avoid launching two instances at logon
			HKEY hKey = NULL;
			if (::RegOpenKeyEx(HKEY_CURRENT_USER, _T("Software\\Microsoft\\Windows\\CurrentVersion\\Run"),
				0, KEY_SET_VALUE, &hKey) == ERROR_SUCCESS)
			{
				::RegDeleteValue(hKey, _T("Ditto"));
				::RegCloseKey(hKey);
			}
		}
		::MessageBox(NULL,
			enable ? _T("已开启「管理员权限开机自启」（开机登录自动以最高权限静默启动，无 UAC 弹窗）。")
			       : _T("已关闭「管理员权限开机自启」。"),
			_T("Dittosd 开机自启"), MB_OK | MB_ICONINFORMATION | MB_TOPMOST);
		return true;
	}

	::MessageBox(NULL,
		_T("设置管理员权限开机自启失败，请确认已同意管理员权限授权。"),
		_T("Dittosd 开机自启"), MB_OK | MB_ICONWARNING | MB_TOPMOST);
	return false;
}

static bool ParseVersionTriplet(const std::string& s, int& maj, int& minv, int& pat)
{
	maj = minv = pat = 0;
	size_t i = 0;
	while (i < s.size() && (s[i] == 'v' || s[i] == 'V' || s[i] == ' '))
		++i;
	if (i >= s.size())
		return false;
	return sscanf_s(s.c_str() + i, "%d.%d.%d", &maj, &minv, &pat) >= 2;
}

static bool GetCurrentExeVersion(int& maj, int& minv, int& pat, CString& outVerText)
{
	maj = minv = pat = 0;
	TCHAR exePath[MAX_PATH] = {};
	if (::GetModuleFileName(NULL, exePath, MAX_PATH) == 0)
		return false;

	DWORD dummy = 0;
	DWORD size = ::GetFileVersionInfoSize(exePath, &dummy);
	if (size == 0)
		return false;

	std::vector<BYTE> buf(size);
	if (!::GetFileVersionInfo(exePath, 0, size, buf.data()))
		return false;

	VS_FIXEDFILEINFO* pInfo = NULL;
	UINT len = 0;
	if (!::VerQueryValue(buf.data(), _T("\\"), (LPVOID*)&pInfo, &len) || pInfo == NULL)
		return false;

	maj = HIWORD(pInfo->dwFileVersionMS);
	minv = LOWORD(pInfo->dwFileVersionMS);
	pat = HIWORD(pInfo->dwFileVersionLS);
	outVerText.Format(_T("v%d.%d.%d"), maj, minv, pat);
	return true;
}

static int CompareVersions(int a1, int a2, int a3, int b1, int b2, int b3)
{
	if (a1 != b1) return a1 < b1 ? -1 : 1;
	if (a2 != b2) return a2 < b2 ? -1 : 1;
	if (a3 != b3) return a3 < b3 ? -1 : 1;
	return 0;
}

static bool WinHttpDownload(const std::wstring& url, std::string* outMemory, const CString* outFilePath)
{
	URL_COMPONENTS uc = {};
	uc.dwStructSize = sizeof(uc);
	wchar_t host[256] = {};
	wchar_t path[2048] = {};
	uc.lpszHostName = host;
	uc.dwHostNameLength = _countof(host);
	uc.lpszUrlPath = path;
	uc.dwUrlPathLength = _countof(path);

	if (!::WinHttpCrackUrl(url.c_str(), (DWORD)url.size(), 0, &uc))
		return false;

	HINTERNET hSession = ::WinHttpOpen(L"Dittosd-Updater/1.0",
		WINHTTP_ACCESS_TYPE_AUTOMATIC_PROXY,
		WINHTTP_NO_PROXY_NAME, WINHTTP_NO_PROXY_BYPASS, 0);
	if (!hSession)
		return false;

	::WinHttpSetTimeouts(hSession, 10000, 15000, 15000, 60000);

	HINTERNET hConnect = ::WinHttpConnect(hSession, host, uc.nPort, 0);
	if (!hConnect)
	{
		::WinHttpCloseHandle(hSession);
		return false;
	}

	DWORD flags = (uc.nScheme == INTERNET_SCHEME_HTTPS) ? WINHTTP_FLAG_SECURE : 0;
	HINTERNET hRequest = ::WinHttpOpenRequest(hConnect, L"GET", path,
		NULL, WINHTTP_NO_REFERER, WINHTTP_DEFAULT_ACCEPT_TYPES, flags);
	if (!hRequest)
	{
		::WinHttpCloseHandle(hConnect);
		::WinHttpCloseHandle(hSession);
		return false;
	}

	DWORD redirectPolicy = WINHTTP_OPTION_REDIRECT_POLICY_ALWAYS;
	::WinHttpSetOption(hRequest, WINHTTP_OPTION_REDIRECT_POLICY, &redirectPolicy, sizeof(redirectPolicy));

	const wchar_t* headers = L"Accept: application/vnd.github+json\r\n";
	BOOL ok = ::WinHttpSendRequest(hRequest, headers, (DWORD)-1L, WINHTTP_NO_REQUEST_DATA, 0, 0, 0) &&
		::WinHttpReceiveResponse(hRequest, NULL);

	DWORD statusCode = 0;
	DWORD statusSize = sizeof(statusCode);
	if (ok)
	{
		::WinHttpQueryHeaders(hRequest, WINHTTP_QUERY_STATUS_CODE | WINHTTP_QUERY_FLAG_NUMBER,
			WINHTTP_HEADER_NAME_BY_INDEX, &statusCode, &statusSize, WINHTTP_NO_HEADER_INDEX);
		if (statusCode < 200 || statusCode >= 300)
			ok = FALSE;
	}

	HANDLE hFile = INVALID_HANDLE_VALUE;
	if (ok && outFilePath != NULL)
	{
		hFile = ::CreateFile(*outFilePath, GENERIC_WRITE, 0, NULL, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, NULL);
		if (hFile == INVALID_HANDLE_VALUE)
			ok = FALSE;
	}

	if (ok)
	{
		std::vector<char> chunk(32768);
		DWORD avail = 0;
		while (::WinHttpQueryDataAvailable(hRequest, &avail) && avail > 0)
		{
			DWORD toRead = avail > chunk.size() ? (DWORD)chunk.size() : avail;
			DWORD read = 0;
			if (!::WinHttpReadData(hRequest, chunk.data(), toRead, &read) || read == 0)
				break;

			if (outMemory != NULL)
			{
				outMemory->append(chunk.data(), read);
			}
			if (hFile != INVALID_HANDLE_VALUE)
			{
				DWORD written = 0;
				if (!::WriteFile(hFile, chunk.data(), read, &written, NULL) || written != read)
				{
					ok = FALSE;
					break;
				}
			}
		}
	}

	if (hFile != INVALID_HANDLE_VALUE)
		::CloseHandle(hFile);
	::WinHttpCloseHandle(hRequest);
	::WinHttpCloseHandle(hConnect);
	::WinHttpCloseHandle(hSession);
	return ok != FALSE;
}

static std::string ExtractJsonStringValue(const std::string& json, const std::string& key, size_t startPos = 0)
{
	std::string pattern = "\"" + key + "\"";
	size_t pos = json.find(pattern, startPos);
	if (pos == std::string::npos)
		return "";
	pos = json.find(':', pos + pattern.size());
	if (pos == std::string::npos)
		return "";
	pos = json.find('"', pos + 1);
	if (pos == std::string::npos)
		return "";
	size_t end = json.find('"', pos + 1);
	if (end == std::string::npos)
		return "";
	return json.substr(pos + 1, end - pos - 1);
}

static std::string FindDittoExeDownloadUrl(const std::string& json)
{
	size_t pos = 0;
	while ((pos = json.find("\"browser_download_url\"", pos)) != std::string::npos)
	{
		std::string url = ExtractJsonStringValue(json, "browser_download_url", pos);
		if (url.size() >= 10)
		{
			std::string tail = url.substr(url.size() - 10);
			if (_stricmp(tail.c_str(), "/Ditto.exe") == 0)
			{
				return url;
			}
		}
		pos += 22;
	}
	return "";
}

static bool VerifyDownloadedExe(const CString& path)
{
	HANDLE hFile = ::CreateFile(path, GENERIC_READ, FILE_SHARE_READ, NULL, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, NULL);
	if (hFile == INVALID_HANDLE_VALUE)
		return false;

	LARGE_INTEGER fileSize = {};
	BOOL sizeOk = ::GetFileSizeEx(hFile, &fileSize);
	BYTE hdr[2] = {};
	DWORD read = 0;
	BOOL readOk = ::ReadFile(hFile, hdr, 2, &read, NULL);
	::CloseHandle(hFile);

	return sizeOk && readOk && read == 2 && hdr[0] == 'M' && hdr[1] == 'Z' && fileSize.QuadPart > 1024 * 1024;
}

static bool CanWriteToDirectory(const CString& exePath)
{
	int slash = exePath.ReverseFind(_T('\\'));
	if (slash < 0)
		return false;
	CString probe = exePath.Left(slash + 1) + _T(".dittosd_write_test.tmp");
	HANDLE h = ::CreateFile(probe, GENERIC_WRITE, 0, NULL, CREATE_ALWAYS, FILE_ATTRIBUTE_TEMPORARY | FILE_FLAG_DELETE_ON_CLOSE, NULL);
	if (h == INVALID_HANDLE_VALUE)
		return false;
	::CloseHandle(h);
	return true;
}

static bool LaunchSelfUpdateScript(const CString& currentExe, const CString& downloadedExe, bool needElevation)
{
	TCHAR tempDir[MAX_PATH] = {};
	if (::GetTempPath(MAX_PATH, tempDir) == 0)
		return false;

	CString batPath;
	batPath.Format(_T("%sdittosd_self_update.cmd"), tempDir);

	DWORD pid = ::GetCurrentProcessId();
	CStringA script;
	CStringA curA(currentExe);
	CStringA newA(downloadedExe);
	CStringA bakA = curA + ".bak";

	script.Format(
		"@echo off\r\n"
		"setlocal\r\n"
		"for /L %%%%i in (1,1,40) do (\r\n"
		"  tasklist /FI \"PID eq %lu\" 2>nul | find \"%lu\" >nul\r\n"
		"  if errorlevel 1 goto :do_copy\r\n"
		"  ping -n 1 -w 300 127.0.0.1 >nul\r\n"
		")\r\n"
		":do_copy\r\n"
		"copy /Y \"%s\" \"%s\" >nul 2>&1\r\n"
		"copy /Y \"%s\" \"%s\" >nul 2>&1\r\n"
		"if errorlevel 1 (\r\n"
		"  ping -n 2 127.0.0.1 >nul\r\n"
		"  copy /Y \"%s\" \"%s\" >nul 2>&1\r\n"
		")\r\n"
		"del /F /Q \"%s\" >nul 2>&1\r\n"
		"start \"\" \"%s\"\r\n"
		"del /F /Q \"%%~f0\" >nul 2>&1\r\n",
		pid, pid,
		(LPCSTR)curA, (LPCSTR)bakA,
		(LPCSTR)newA, (LPCSTR)curA,
		(LPCSTR)newA, (LPCSTR)curA,
		(LPCSTR)newA,
		(LPCSTR)curA);

	HANDLE hBat = ::CreateFile(batPath, GENERIC_WRITE, 0, NULL, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, NULL);
	if (hBat == INVALID_HANDLE_VALUE)
		return false;
	DWORD written = 0;
	::WriteFile(hBat, (LPCSTR)script, script.GetLength(), &written, NULL);
	::CloseHandle(hBat);

	SHELLEXECUTEINFO sei = {};
	sei.cbSize = sizeof(sei);
	sei.lpVerb = needElevation ? _T("runas") : _T("open");
	sei.lpFile = _T("cmd.exe");
	CString params;
	params.Format(_T("/C \"%s\""), (LPCTSTR)batPath);
	sei.lpParameters = params;
	sei.nShow = SW_HIDE;

	return ::ShellExecuteEx(&sei) != FALSE;
}

void CQuickTapUpdater::CheckForUpdatesAsync(HWND mainHwnd)
{
	if (::InterlockedCompareExchange(&s_updateCheckInProgress, 1, 0) != 0)
	{
		::MessageBox(NULL, _T("正在检查更新中，请稍候..."), _T("Dittosd 检查更新"), MB_OK | MB_ICONINFORMATION | MB_TOPMOST);
		return;
	}

	AfxBeginThread(UpdateWorkerThread, (LPVOID)mainHwnd);
}

UINT AFX_CDECL CQuickTapUpdater::UpdateWorkerThread(LPVOID pParam)
{
	HWND mainHwnd = (HWND)pParam;

	std::string json;
	const std::wstring apiUrl = L"https://api.github.com/repos/yefire8411/Dittosd/releases/latest";
	if (!WinHttpDownload(apiUrl, &json, NULL) || json.empty())
	{
		::InterlockedExchange(&s_updateCheckInProgress, 0);
		::MessageBox(NULL,
			_T("检查更新失败，无法连接 GitHub（请检查网络后重试）。"),
			_T("Dittosd 检查更新"), MB_OK | MB_ICONWARNING | MB_TOPMOST);
		return 0;
	}

	std::string tagName = ExtractJsonStringValue(json, "tag_name");
	std::string exeUrl = FindDittoExeDownloadUrl(json);

	int remMaj = 0, remMin = 0, remPat = 0;
	if (!ParseVersionTriplet(tagName, remMaj, remMin, remPat) || exeUrl.empty())
	{
		::InterlockedExchange(&s_updateCheckInProgress, 0);
		::MessageBox(NULL,
			_T("未在 GitHub Releases 找到可用的更新包。"),
			_T("Dittosd 检查更新"), MB_OK | MB_ICONINFORMATION | MB_TOPMOST);
		return 0;
	}

	int curMaj = 0, curMin = 0, curPat = 0;
	CString curVerText = _T("未知");
	GetCurrentExeVersion(curMaj, curMin, curPat, curVerText);

	CString remVerText(tagName.c_str());
	if (CompareVersions(curMaj, curMin, curPat, remMaj, remMin, remPat) >= 0)
	{
		::InterlockedExchange(&s_updateCheckInProgress, 0);
		CString msg;
		msg.Format(_T("当前已是最新版本（%s）。"), (LPCTSTR)curVerText);
		::MessageBox(NULL, msg, _T("Dittosd 检查更新"), MB_OK | MB_ICONINFORMATION | MB_TOPMOST);
		return 0;
	}

	CString prompt;
	prompt.Format(_T("发现新版本 %s（当前版本 %s）。\n\n是否立即自动下载并更新重启？"),
		(LPCTSTR)remVerText, (LPCTSTR)curVerText);
	if (::MessageBox(NULL, prompt, _T("Dittosd 发现新版本"), MB_YESNO | MB_ICONQUESTION | MB_TOPMOST) != IDYES)
	{
		::InterlockedExchange(&s_updateCheckInProgress, 0);
		return 0;
	}

	TCHAR tempDir[MAX_PATH] = {};
	::GetTempPath(MAX_PATH, tempDir);
	CString tempExe;
	tempExe.Format(_T("%sDittosd_update_%s.exe"), tempDir, (LPCTSTR)remVerText);

	std::wstring wExeUrl(exeUrl.begin(), exeUrl.end());
	if (!WinHttpDownload(wExeUrl, NULL, &tempExe) || !VerifyDownloadedExe(tempExe))
	{
		::DeleteFile(tempExe);
		::InterlockedExchange(&s_updateCheckInProgress, 0);
		::MessageBox(NULL,
			_T("下载新版本失败或文件校验未通过，请稍后重试。"),
			_T("Dittosd 自动更新"), MB_OK | MB_ICONERROR | MB_TOPMOST);
		return 0;
	}

	TCHAR currentExe[MAX_PATH] = {};
	::GetModuleFileName(NULL, currentExe, MAX_PATH);
	bool needElevation = !CanWriteToDirectory(currentExe);

	if (!LaunchSelfUpdateScript(currentExe, tempExe, needElevation))
	{
		::DeleteFile(tempExe);
		::InterlockedExchange(&s_updateCheckInProgress, 0);
		::MessageBox(NULL,
			_T("启动自动更新替换程序失败（可能是取消了权限授权）。"),
			_T("Dittosd 自动更新"), MB_OK | MB_ICONWARNING | MB_TOPMOST);
		return 0;
	}

	::InterlockedExchange(&s_updateCheckInProgress, 0);
	if (mainHwnd != NULL && ::IsWindow(mainHwnd))
	{
		::PostMessage(mainHwnd, WM_CLOSE, 0, 0);
	}
	return 0;
}
