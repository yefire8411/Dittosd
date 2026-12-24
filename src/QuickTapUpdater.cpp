#include "stdafx.h"
#include "CP_Main.h"
#include "QuickTapUpdater.h"
#include <winhttp.h>
#include <shellapi.h>
#include <commctrl.h>
#include <string>
#include <vector>

#pragma comment(lib, "winhttp.lib")
#pragma comment(lib, "version.lib")

static volatile LONG s_updateCheckInProgress = 0;

struct AboutDialogState
{
	HWND mainHwnd;
	HWND dlgHwnd;
	bool closed;
	AboutDialogState() : mainHwnd(NULL), dlgHwnd(NULL), closed(false) {}
};

static AboutDialogState* s_activeAbout = NULL;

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

static void SetDialogFooter(AboutDialogState* st, const CString& text)
{
	if (st != NULL && !st->closed && st->dlgHwnd != NULL && ::IsWindow(st->dlgHwnd))
	{
		::SendMessage(st->dlgHwnd, TDM_SET_ELEMENT_TEXT, TDE_FOOTER, (LPARAM)(LPCTSTR)text);
	}
}

static void SetDialogProgress(AboutDialogState* st, bool marquee, int percent)
{
	if (st == NULL || st->closed || st->dlgHwnd == NULL || !::IsWindow(st->dlgHwnd))
		return;

	if (marquee)
	{
		::SendMessage(st->dlgHwnd, TDM_SET_MARQUEE_PROGRESS_BAR, TRUE, 0);
		::SendMessage(st->dlgHwnd, TDM_SET_PROGRESS_BAR_MARQUEE, TRUE, 30);
	}
	else
	{
		::SendMessage(st->dlgHwnd, TDM_SET_PROGRESS_BAR_MARQUEE, FALSE, 0);
		::SendMessage(st->dlgHwnd, TDM_SET_MARQUEE_PROGRESS_BAR, FALSE, 0);
		::SendMessage(st->dlgHwnd, TDM_SET_PROGRESS_BAR_RANGE, 0, MAKELPARAM(0, 100));
		::SendMessage(st->dlgHwnd, TDM_SET_PROGRESS_BAR_POS, (WPARAM)percent, 0);
	}
}

// Fetch latest release tag via github.com/releases/latest 302 Location (no API rate limit!)
static bool FetchLatestTagViaRedirect(std::string& outTag, CString& outErr)
{
	HINTERNET hSession = ::WinHttpOpen(L"Dittosd-Updater/1.0",
		WINHTTP_ACCESS_TYPE_AUTOMATIC_PROXY,
		WINHTTP_NO_PROXY_NAME, WINHTTP_NO_PROXY_BYPASS, 0);
	if (!hSession)
	{
		outErr.Format(_T("初始化网络失败 (错误码 %lu)"), ::GetLastError());
		return false;
	}

	::WinHttpSetTimeouts(hSession, 10000, 15000, 15000, 20000);

	HINTERNET hConnect = ::WinHttpConnect(hSession, L"github.com", INTERNET_DEFAULT_HTTPS_PORT, 0);
	if (!hConnect)
	{
		outErr.Format(_T("连接 github.com 失败 (错误码 %lu)"), ::GetLastError());
		::WinHttpCloseHandle(hSession);
		return false;
	}

	HINTERNET hRequest = ::WinHttpOpenRequest(hConnect, L"HEAD", L"/yefire8411/Dittosd/releases/latest",
		NULL, WINHTTP_NO_REFERER, WINHTTP_DEFAULT_ACCEPT_TYPES, WINHTTP_FLAG_SECURE);
	if (!hRequest)
	{
		outErr.Format(_T("创建请求失败 (错误码 %lu)"), ::GetLastError());
		::WinHttpCloseHandle(hConnect);
		::WinHttpCloseHandle(hSession);
		return false;
	}

	DWORD noRedirect = WINHTTP_OPTION_REDIRECT_POLICY_NEVER;
	::WinHttpSetOption(hRequest, WINHTTP_OPTION_REDIRECT_POLICY, &noRedirect, sizeof(noRedirect));

	bool ok = false;
	if (::WinHttpSendRequest(hRequest, WINHTTP_NO_ADDITIONAL_HEADERS, 0, WINHTTP_NO_REQUEST_DATA, 0, 0, 0) &&
		::WinHttpReceiveResponse(hRequest, NULL))
	{
		DWORD statusCode = 0;
		DWORD statusSize = sizeof(statusCode);
		::WinHttpQueryHeaders(hRequest, WINHTTP_QUERY_STATUS_CODE | WINHTTP_QUERY_FLAG_NUMBER,
			WINHTTP_HEADER_NAME_BY_INDEX, &statusCode, &statusSize, WINHTTP_NO_HEADER_INDEX);

		if (statusCode >= 300 && statusCode < 400)
		{
			wchar_t loc[1024] = {};
			DWORD locSize = sizeof(loc);
			if (::WinHttpQueryHeaders(hRequest, WINHTTP_QUERY_LOCATION,
				WINHTTP_HEADER_NAME_BY_INDEX, loc, &locSize, WINHTTP_NO_HEADER_INDEX))
			{
				CStringA locA(loc);
				int tagPos = locA.Find("/tag/");
				if (tagPos >= 0)
				{
					CStringA tag = locA.Mid(tagPos + 5);
					int qPos = tag.Find('?');
					if (qPos >= 0) tag = tag.Left(qPos);
					tag.Trim();
					if (!tag.IsEmpty())
					{
						outTag = (LPCSTR)tag;
						ok = true;
					}
				}
			}
		}
		else
		{
			outErr.Format(_T("GitHub 返回异常状态码 HTTP %lu"), statusCode);
		}
	}
	else
	{
		outErr.Format(_T("无法连接 GitHub (错误码 %lu)"), ::GetLastError());
	}

	::WinHttpCloseHandle(hRequest);
	::WinHttpCloseHandle(hConnect);
	::WinHttpCloseHandle(hSession);
	return ok;
}

static bool WinHttpDownloadFile(const std::wstring& url, const CString& outFilePath,
	AboutDialogState* st, const CString& verText, CString& outErr)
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
	{
		outErr = _T("下载地址格式无效");
		return false;
	}

	HINTERNET hSession = ::WinHttpOpen(L"Dittosd-Updater/1.0",
		WINHTTP_ACCESS_TYPE_AUTOMATIC_PROXY,
		WINHTTP_NO_PROXY_NAME, WINHTTP_NO_PROXY_BYPASS, 0);
	if (!hSession)
	{
		outErr.Format(_T("初始化下载会话失败 (错误码 %lu)"), ::GetLastError());
		return false;
	}

	::WinHttpSetTimeouts(hSession, 15000, 20000, 30000, 180000);

	HINTERNET hConnect = ::WinHttpConnect(hSession, host, uc.nPort, 0);
	if (!hConnect)
	{
		outErr.Format(_T("连接下载服务器失败 (错误码 %lu)"), ::GetLastError());
		::WinHttpCloseHandle(hSession);
		return false;
	}

	DWORD flags = (uc.nScheme == INTERNET_SCHEME_HTTPS) ? WINHTTP_FLAG_SECURE : 0;
	HINTERNET hRequest = ::WinHttpOpenRequest(hConnect, L"GET", path,
		NULL, WINHTTP_NO_REFERER, WINHTTP_DEFAULT_ACCEPT_TYPES, flags);
	if (!hRequest)
	{
		outErr.Format(_T("创建下载请求失败 (错误码 %lu)"), ::GetLastError());
		::WinHttpCloseHandle(hConnect);
		::WinHttpCloseHandle(hSession);
		return false;
	}

	DWORD redirectPolicy = WINHTTP_OPTION_REDIRECT_POLICY_ALWAYS;
	::WinHttpSetOption(hRequest, WINHTTP_OPTION_REDIRECT_POLICY, &redirectPolicy, sizeof(redirectPolicy));

	const wchar_t* headers = L"Accept: application/octet-stream\r\n";
	BOOL ok = ::WinHttpSendRequest(hRequest, headers, (DWORD)-1L, WINHTTP_NO_REQUEST_DATA, 0, 0, 0) &&
		::WinHttpReceiveResponse(hRequest, NULL);

	DWORD statusCode = 0;
	DWORD statusSize = sizeof(statusCode);
	ULONGLONG contentLength = 0;
	if (ok)
	{
		::WinHttpQueryHeaders(hRequest, WINHTTP_QUERY_STATUS_CODE | WINHTTP_QUERY_FLAG_NUMBER,
			WINHTTP_HEADER_NAME_BY_INDEX, &statusCode, &statusSize, WINHTTP_NO_HEADER_INDEX);
		if (statusCode < 200 || statusCode >= 300)
		{
			outErr.Format(_T("下载失败 (HTTP %lu)"), statusCode);
			ok = FALSE;
		}

		wchar_t clBuf[64] = {};
		DWORD clSize = sizeof(clBuf);
		if (ok && ::WinHttpQueryHeaders(hRequest, WINHTTP_QUERY_CONTENT_LENGTH,
			WINHTTP_HEADER_NAME_BY_INDEX, clBuf, &clSize, WINHTTP_NO_HEADER_INDEX))
		{
			contentLength = _wcstoui64(clBuf, NULL, 10);
		}
	}
	else
	{
		outErr.Format(_T("连接下载服务器失败 (错误码 %lu)"), ::GetLastError());
	}

	HANDLE hFile = INVALID_HANDLE_VALUE;
	if (ok)
	{
		hFile = ::CreateFile(outFilePath, GENERIC_WRITE, 0, NULL, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, NULL);
		if (hFile == INVALID_HANDLE_VALUE)
		{
			outErr = _T("创建临时更新文件失败");
			ok = FALSE;
		}
	}

	ULONGLONG totalBytes = 0;
	DWORD lastUiTick = 0;
	if (ok)
	{
		std::vector<char> chunk(65536);
		for (;;)
		{
			if (st != NULL && st->closed)
			{
				outErr = _T("已取消下载");
				ok = FALSE;
				break;
			}

			DWORD avail = 0;
			if (!::WinHttpQueryDataAvailable(hRequest, &avail))
			{
				outErr.Format(_T("下载中断 (错误码 %lu)"), ::GetLastError());
				ok = FALSE;
				break;
			}
			if (avail == 0)
			{
				break; // Clean EOF
			}

			DWORD remaining = avail;
			while (remaining > 0)
			{
				DWORD toRead = remaining > chunk.size() ? (DWORD)chunk.size() : remaining;
				DWORD read = 0;
				if (!::WinHttpReadData(hRequest, chunk.data(), toRead, &read) || read == 0)
				{
					outErr.Format(_T("读取下载流中断 (错误码 %lu)"), ::GetLastError());
					ok = FALSE;
					break;
				}
				remaining -= read;
				totalBytes += read;

				DWORD written = 0;
				if (!::WriteFile(hFile, chunk.data(), read, &written, NULL) || written != read)
				{
					outErr = _T("写入临时文件失败");
					ok = FALSE;
					break;
				}

				DWORD now = ::GetTickCount();
				if (now - lastUiTick >= 120)
				{
					lastUiTick = now;
					if (contentLength > 0)
					{
						int pct = (int)((totalBytes * 100) / contentLength);
						if (pct > 100) pct = 100;
						SetDialogProgress(st, false, pct);
						CString status;
						status.Format(_T("正在下载 %s... %d%% (%.2f / %.2f MB)"),
							(LPCTSTR)verText, pct,
							(double)totalBytes / (1024.0 * 1024.0),
							(double)contentLength / (1024.0 * 1024.0));
						SetDialogFooter(st, status);
					}
					else
					{
						CString status;
						status.Format(_T("正在下载 %s... %.2f MB"),
							(LPCTSTR)verText, (double)totalBytes / (1024.0 * 1024.0));
						SetDialogFooter(st, status);
					}
				}
			}
			if (!ok)
				break;
		}
	}

	if (ok && contentLength > 0 && totalBytes != contentLength)
	{
		outErr.Format(_T("下载不完整 (%.2f / %.2f MB)，已保留当前版本"),
			(double)totalBytes / (1024.0 * 1024.0),
			(double)contentLength / (1024.0 * 1024.0));
		ok = FALSE;
	}

	if (hFile != INVALID_HANDLE_VALUE)
		::CloseHandle(hFile);
	::WinHttpCloseHandle(hRequest);
	::WinHttpCloseHandle(hConnect);
	::WinHttpCloseHandle(hSession);
	return ok != FALSE;
}

static bool VerifyDownloadedExe(const CString& path)
{
	HANDLE hFile = ::CreateFile(path, GENERIC_READ, FILE_SHARE_READ, NULL, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, NULL);
	if (hFile == INVALID_HANDLE_VALUE)
		return false;

	LARGE_INTEGER fileSize = {};
	BOOL sizeOk = ::GetFileSizeEx(hFile, &fileSize);
	if (!sizeOk || fileSize.QuadPart < 2 * 1024 * 1024)
	{
		::CloseHandle(hFile);
		return false;
	}

	IMAGE_DOS_HEADER dosHdr = {};
	DWORD read = 0;
	if (!::ReadFile(hFile, &dosHdr, sizeof(dosHdr), &read, NULL) || read != sizeof(dosHdr) ||
		dosHdr.e_magic != IMAGE_DOS_SIGNATURE || dosHdr.e_lfanew <= 0 ||
		(LONGLONG)dosHdr.e_lfanew + (LONGLONG)sizeof(DWORD) + (LONGLONG)sizeof(IMAGE_FILE_HEADER) > fileSize.QuadPart)
	{
		::CloseHandle(hFile);
		return false;
	}

	LARGE_INTEGER pePos = {};
	pePos.QuadPart = dosHdr.e_lfanew;
	DWORD peSig = 0;
	IMAGE_FILE_HEADER fileHdr = {};
	bool peOk = ::SetFilePointerEx(hFile, pePos, NULL, FILE_BEGIN) &&
		::ReadFile(hFile, &peSig, sizeof(peSig), &read, NULL) && read == sizeof(peSig) &&
		peSig == IMAGE_NT_SIGNATURE &&
		::ReadFile(hFile, &fileHdr, sizeof(fileHdr), &read, NULL) && read == sizeof(fileHdr) &&
		fileHdr.Machine == IMAGE_FILE_MACHINE_AMD64;

	::CloseHandle(hFile);
	return peOk;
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
		"if not exist \"%s\" goto :launch\r\n"
		"copy /Y \"%s\" \"%s\" >nul 2>&1\r\n"
		"copy /Y \"%s\" \"%s\" >nul 2>&1\r\n"
		"if errorlevel 1 (\r\n"
		"  ping -n 2 127.0.0.1 >nul\r\n"
		"  copy /Y \"%s\" \"%s\" >nul 2>&1\r\n"
		")\r\n"
		"if errorlevel 1 (\r\n"
		"  if exist \"%s\" copy /Y \"%s\" \"%s\" >nul 2>&1\r\n"
		")\r\n"
		"del /F /Q \"%s\" >nul 2>&1\r\n"
		":launch\r\n"
		"start \"\" \"%s\"\r\n"
		"del /F /Q \"%%~f0\" >nul 2>&1\r\n",
		pid, pid,
		(LPCSTR)newA,
		(LPCSTR)curA, (LPCSTR)bakA,
		(LPCSTR)newA, (LPCSTR)curA,
		(LPCSTR)newA, (LPCSTR)curA,
		(LPCSTR)bakA, (LPCSTR)bakA, (LPCSTR)curA,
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
		if (s_activeAbout != NULL)
		{
			SetDialogFooter(s_activeAbout, _T("正在检查或下载更新中，请稍候..."));
		}
		return;
	}

	AfxBeginThread(UpdateWorkerThread, (LPVOID)mainHwnd);
}

void CQuickTapUpdater::CheckForUpdatesSilentAsync(HWND mainHwnd)
{
	if (::InterlockedCompareExchange(&s_updateCheckInProgress, 1, 0) != 0)
		return;

	AfxBeginThread(SilentUpdateWorkerThread, (LPVOID)mainHwnd);
}

UINT AFX_CDECL CQuickTapUpdater::SilentUpdateWorkerThread(LPVOID pParam)
{
	HWND mainHwnd = (HWND)pParam;
	::Sleep(5000);

	if (mainHwnd == NULL || !::IsWindow(mainHwnd))
	{
		::InterlockedExchange(&s_updateCheckInProgress, 0);
		return 0;
	}

	std::string tagName;
	CString errMsg;
	if (!FetchLatestTagViaRedirect(tagName, errMsg))
	{
		::InterlockedExchange(&s_updateCheckInProgress, 0);
		return 0;
	}

	int remMaj = 0, remMin = 0, remPat = 0;
	if (!ParseVersionTriplet(tagName, remMaj, remMin, remPat))
	{
		::InterlockedExchange(&s_updateCheckInProgress, 0);
		return 0;
	}

	int curMaj = 0, curMin = 0, curPat = 0;
	CString curVerText = _T("未知");
	GetCurrentExeVersion(curMaj, curMin, curPat, curVerText);

	if (CompareVersions(curMaj, curMin, curPat, remMaj, remMin, remPat) >= 0)
	{
		::InterlockedExchange(&s_updateCheckInProgress, 0);
		return 0;
	}

	CString remVerText(tagName.c_str());
	CString prompt;
	prompt.Format(_T("发现 Dittosd 新版本 %s（当前版本 %s）。\n\n是否立即下载并自动更新重启？"),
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

	std::string urlA = "https://github.com/yefire8411/Dittosd/releases/download/" + tagName + "/Ditto.exe";
	std::wstring wExeUrl(urlA.begin(), urlA.end());

	CString dlErr;
	if (!WinHttpDownloadFile(wExeUrl, tempExe, NULL, remVerText, dlErr) || !VerifyDownloadedExe(tempExe))
	{
		::DeleteFile(tempExe);
		::InterlockedExchange(&s_updateCheckInProgress, 0);
		::MessageBox(NULL,
			dlErr.IsEmpty() ? _T("下载新版本失败或文件不完整，已保留当前版本。") : dlErr,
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
		::MessageBox(NULL, _T("启动更新替换脚本失败（可能是取消了权限授权）。"),
			_T("Dittosd 自动更新"), MB_OK | MB_ICONWARNING | MB_TOPMOST);
		return 0;
	}

	::InterlockedExchange(&s_updateCheckInProgress, 0);
	if (::IsWindow(mainHwnd))
	{
		::PostMessage(mainHwnd, WM_CLOSE, 0, 0);
	}
	return 0;
}

UINT AFX_CDECL CQuickTapUpdater::UpdateWorkerThread(LPVOID pParam)
{
	HWND mainHwnd = (HWND)pParam;
	AboutDialogState* st = s_activeAbout;

	SetDialogFooter(st, _T("正在检查更新..."));
	SetDialogProgress(st, true, 0);

	std::string tagName;
	CString errMsg;
	if (!FetchLatestTagViaRedirect(tagName, errMsg))
	{
		SetDialogProgress(st, false, 0);
		CString failText;
		failText.Format(_T("检查失败：%s（请检查网络或系统代理）"), (LPCTSTR)errMsg);
		SetDialogFooter(st, failText);
		if (st == NULL || st->closed)
		{
			::MessageBox(NULL, failText, _T("Dittosd 检查更新"), MB_OK | MB_ICONWARNING | MB_TOPMOST);
		}
		::InterlockedExchange(&s_updateCheckInProgress, 0);
		return 0;
	}

	int remMaj = 0, remMin = 0, remPat = 0;
	if (!ParseVersionTriplet(tagName, remMaj, remMin, remPat))
	{
		SetDialogProgress(st, false, 0);
		SetDialogFooter(st, _T("检查失败：无法解析远程版本号"));
		::InterlockedExchange(&s_updateCheckInProgress, 0);
		return 0;
	}

	int curMaj = 0, curMin = 0, curPat = 0;
	CString curVerText = _T("未知");
	GetCurrentExeVersion(curMaj, curMin, curPat, curVerText);

	CString remVerText(tagName.c_str());
	if (CompareVersions(curMaj, curMin, curPat, remMaj, remMin, remPat) >= 0)
	{
		SetDialogProgress(st, false, 100);
		CString okText;
		okText.Format(_T("当前已是最新版本（%s）"), (LPCTSTR)curVerText);
		SetDialogFooter(st, okText);
		if (st == NULL || st->closed)
		{
			::MessageBox(NULL, okText, _T("Dittosd 检查更新"), MB_OK | MB_ICONINFORMATION | MB_TOPMOST);
		}
		::InterlockedExchange(&s_updateCheckInProgress, 0);
		return 0;
	}

	SetDialogProgress(st, false, 0);
	CString foundText;
	foundText.Format(_T("发现新版本 %s（当前 %s），等待确认更新..."), (LPCTSTR)remVerText, (LPCTSTR)curVerText);
	SetDialogFooter(st, foundText);

	CString prompt;
	prompt.Format(_T("发现新版本 %s（当前版本 %s）。\n\n是否立即下载并自动更新重启？"),
		(LPCTSTR)remVerText, (LPCTSTR)curVerText);
	HWND parentForMsg = (st != NULL && !st->closed && st->dlgHwnd != NULL) ? st->dlgHwnd : NULL;
	if (::MessageBox(parentForMsg, prompt, _T("Dittosd 发现新版本"), MB_YESNO | MB_ICONQUESTION | MB_TOPMOST) != IDYES)
	{
		CString skipText;
		skipText.Format(_T("有可用新版本 %s（当前 %s）"), (LPCTSTR)remVerText, (LPCTSTR)curVerText);
		SetDialogFooter(st, skipText);
		::InterlockedExchange(&s_updateCheckInProgress, 0);
		return 0;
	}

	CString dlStart;
	dlStart.Format(_T("正在下载 %s... 0%%"), (LPCTSTR)remVerText);
	SetDialogFooter(st, dlStart);
	SetDialogProgress(st, false, 0);

	TCHAR tempDir[MAX_PATH] = {};
	::GetTempPath(MAX_PATH, tempDir);
	CString tempExe;
	tempExe.Format(_T("%sDittosd_update_%s.exe"), tempDir, (LPCTSTR)remVerText);

	std::string urlA = "https://github.com/yefire8411/Dittosd/releases/download/" + tagName + "/Ditto.exe";
	std::wstring wExeUrl(urlA.begin(), urlA.end());

	CString dlErr;
	if (!WinHttpDownloadFile(wExeUrl, tempExe, st, remVerText, dlErr) || !VerifyDownloadedExe(tempExe))
	{
		::DeleteFile(tempExe);
		SetDialogProgress(st, false, 0);
		CString failDl;
		if (dlErr.IsEmpty())
			failDl = _T("下载文件校验未通过，已保留当前版本");
		else
			failDl = dlErr;
		SetDialogFooter(st, failDl);
		if (st == NULL || st->closed)
		{
			::MessageBox(NULL, failDl, _T("Dittosd 自动更新"), MB_OK | MB_ICONERROR | MB_TOPMOST);
		}
		::InterlockedExchange(&s_updateCheckInProgress, 0);
		return 0;
	}

	SetDialogProgress(st, false, 100);
	SetDialogFooter(st, _T("下载校验通过，正在替换并重启..."));

	TCHAR currentExe[MAX_PATH] = {};
	::GetModuleFileName(NULL, currentExe, MAX_PATH);
	bool needElevation = !CanWriteToDirectory(currentExe);

	if (!LaunchSelfUpdateScript(currentExe, tempExe, needElevation))
	{
		::DeleteFile(tempExe);
		SetDialogProgress(st, false, 0);
		SetDialogFooter(st, _T("启动更新脚本失败（可能是取消了权限授权）"));
		::InterlockedExchange(&s_updateCheckInProgress, 0);
		return 0;
	}

	::InterlockedExchange(&s_updateCheckInProgress, 0);
	if (st != NULL && !st->closed && st->dlgHwnd != NULL && ::IsWindow(st->dlgHwnd))
	{
		::PostMessage(st->dlgHwnd, WM_CLOSE, 0, 0);
	}
	if (mainHwnd != NULL && ::IsWindow(mainHwnd))
	{
		::PostMessage(mainHwnd, WM_CLOSE, 0, 0);
	}
	return 0;
}

static HRESULT CALLBACK AboutTaskDialogCallback(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam, LONG_PTR lpRefData)
{
	AboutDialogState* st = reinterpret_cast<AboutDialogState*>(lpRefData);
	if (msg == TDN_CREATED)
	{
		if (st != NULL)
		{
			st->dlgHwnd = hwnd;
		}
		// Center the About dialog on the current monitor work area
		CRect rcDlg;
		if (::GetWindowRect(hwnd, &rcDlg))
		{
			CPoint ptCursor;
			::GetCursorPos(&ptCursor);
			HMONITOR hMon = ::MonitorFromPoint(ptCursor, MONITOR_DEFAULTTONEAREST);
			MONITORINFO mi = {};
			mi.cbSize = sizeof(mi);
			CRect rcWork(0, 0, ::GetSystemMetrics(SM_CXSCREEN), ::GetSystemMetrics(SM_CYSCREEN));
			if (hMon != NULL && ::GetMonitorInfo(hMon, &mi))
			{
				rcWork = mi.rcWork;
			}
			int x = rcWork.left + (rcWork.Width() - rcDlg.Width()) / 2;
			int y = rcWork.top + (rcWork.Height() - rcDlg.Height()) / 2;
			::SetWindowPos(hwnd, HWND_TOPMOST, x, y, 0, 0, SWP_NOSIZE | SWP_NOACTIVATE);
		}
	}
	else if (msg == TDN_HYPERLINK_CLICKED && lParam != 0)
	{
		::ShellExecute(NULL, _T("open"), (LPCTSTR)lParam, NULL, NULL, SW_SHOWNORMAL);
	}
	else if (msg == TDN_BUTTON_CLICKED)
	{
		if (wParam == 1001)
		{
			if (st != NULL)
			{
				CQuickTapUpdater::CheckForUpdatesAsync(st->mainHwnd);
			}
			return S_FALSE; // Keep About dialog open to show live status & download progress
		}
		if (wParam == 1002)
		{
			::ShellExecute(NULL, _T("open"), _T("https://github.com/yefire8411/Dittosd"), NULL, NULL, SW_SHOWNORMAL);
			return S_FALSE;
		}
	}
	else if (msg == TDN_VERIFICATION_CLICKED)
	{
		CGetSetOptions::SetQuickTapAutoCheckUpdate(wParam != 0 ? TRUE : FALSE);
	}
	else if (msg == TDN_DESTROYED)
	{
		if (st != NULL)
		{
			st->closed = true;
			st->dlgHwnd = NULL;
		}
	}
	return S_OK;
}

void CQuickTapUpdater::ShowAboutDialog(HWND mainHwnd)
{
	int maj = 0, minv = 0, pat = 0;
	CString verText = _T("v3.25");
	GetCurrentExeVersion(maj, minv, pat, verText);

	CString mainInstruction;
	mainInstruction.Format(_T("Dittosd %s（Ditto 快贴增强定制版）"), (LPCTSTR)verText);

	CString content =
		_T("作者：yefire8411（基于 Ditto / sabrogden 开源项目定制增强）\r\n")
		_T("GitHub：<a href=\"https://github.com/yefire8411/Dittosd\">https://github.com/yefire8411/Dittosd</a>\r\n\r\n")
		_T("核心增强功能：\r\n")
		_T("• 快贴模式（原 VV 模式）：双击 ; / CapsLock / , / ` / v 光标旁无焦点弹出，默认 9 行（5~9 行可调），1-9/空格直贴、自动清理残留字符、支持过滤与纯文本/图片文件粘贴切换\r\n")
		_T("• 一键转入搜索：快贴中按 Tab 或点击底部「搜索」按钮自动清理并呼出 Ditto 原生搜索\r\n")
		_T("• 分辨率/DPI 与远程兼容：实时刷新 Per-Monitor DPI 防止窗口变大，兼容 RustDesk 等远程桌面退格与定位\r\n")
		_T("• 系统增强：托盘一键「以管理员身份重启」、「管理员权限开机自启」（免 UAC）与页内自动更新");

	CString initialFooter;
	initialFooter.Format(_T("当前版本：%s（点击上方「检查更新」检测新版本）"), (LPCTSTR)verText);

	HMODULE hComCtl = ::GetModuleHandle(_T("Comctl32.dll"));
	if (hComCtl == NULL)
		hComCtl = ::LoadLibrary(_T("Comctl32.dll"));

	typedef HRESULT(WINAPI* TaskDialogIndirectFn)(const TASKDIALOGCONFIG*, int*, int*, BOOL*);
	TaskDialogIndirectFn pTaskDialogIndirect = hComCtl
		? (TaskDialogIndirectFn)::GetProcAddress(hComCtl, "TaskDialogIndirect")
		: NULL;

	if (pTaskDialogIndirect != NULL)
	{
		AboutDialogState state;
		state.mainHwnd = mainHwnd;
		s_activeAbout = &state;

		TASKDIALOG_BUTTON buttons[2] = {
			{ 1001, _T("检查更新") },
			{ 1002, _T("在 GitHub 查看项目") }
		};
		TASKDIALOGCONFIG tdc = {};
		tdc.cbSize = sizeof(tdc);
		tdc.hwndParent = NULL;
		tdc.dwFlags = TDF_ENABLE_HYPERLINKS | TDF_ALLOW_DIALOG_CANCELLATION | TDF_SHOW_PROGRESS_BAR;
		if (CGetSetOptions::GetQuickTapAutoCheckUpdate())
		{
			tdc.dwFlags |= TDF_VERIFICATION_FLAG_CHECKED;
		}
		tdc.dwCommonButtons = TDCBF_CLOSE_BUTTON;
		tdc.pszWindowTitle = _T("关于 Dittosd");
		tdc.pszMainIcon = TD_INFORMATION_ICON;
		tdc.pszMainInstruction = mainInstruction;
		tdc.pszContent = content;
		tdc.pszVerificationText = _T("启动时自动检查更新（发现新版本时提示）");
		tdc.pszFooter = initialFooter;
		tdc.cButtons = 2;
		tdc.pButtons = buttons;
		tdc.pfCallback = AboutTaskDialogCallback;
		tdc.lpCallbackData = (LONG_PTR)&state;

		int pressedBtn = 0;
		pTaskDialogIndirect(&tdc, &pressedBtn, NULL, NULL);

		state.closed = true;
		s_activeAbout = NULL;
		return;
	}

	CString fallback;
	fallback.Format(
		_T("%s\n\n作者：yefire8411（基于 Ditto 定制增强）\nGitHub：https://github.com/yefire8411/Dittosd\n\n")
		_T("是否打开 GitHub 主页？"),
		(LPCTSTR)mainInstruction);
	if (::MessageBox(mainHwnd, fallback, _T("关于 Dittosd"), MB_YESNO | MB_ICONINFORMATION | MB_TOPMOST) == IDYES)
	{
		::ShellExecute(NULL, _T("open"), _T("https://github.com/yefire8411/Dittosd"), NULL, NULL, SW_SHOWNORMAL);
	}
}
