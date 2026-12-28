#include "stdafx.h"
#include "CP_Main.h"
#include "QuickTapImagePreviewWnd.h"
#include "ImageHelper.h"
#include <shlobj.h>
#include <process.h>
#include <algorithm>

#pragma comment(lib, "msimg32.lib")

static const TCHAR* QUICKTAP_PREVIEW_WND_CLASS = _T("DittosdQuickTapImagePreviewWnd");

CQuickTapImagePreviewWnd* CQuickTapImagePreviewWnd::s_shared = NULL;

BEGIN_MESSAGE_MAP(CQuickTapImagePreviewWnd, CWnd)
	ON_WM_PAINT()
	ON_WM_ERASEBKGND()
	ON_WM_MOUSEACTIVATE()
	ON_WM_TIMER()
	ON_WM_DESTROY()
	ON_MESSAGE(WM_QUICKTAP_PREVIEW_READY, OnPreviewReady)
END_MESSAGE_MAP()

CQuickTapImagePreviewWnd& CQuickTapImagePreviewWnd::GetShared()
{
	if (s_shared == NULL)
	{
		s_shared = new CQuickTapImagePreviewWnd();
	}
	return *s_shared;
}

void CQuickTapImagePreviewWnd::HideShared(HWND ownerWnd)
{
	if (s_shared != NULL)
	{
		s_shared->HidePreview(ownerWnd);
	}
}

void CQuickTapImagePreviewWnd::InvalidateSharedClipCache(int clipId)
{
	if (s_shared != NULL)
	{
		s_shared->InvalidateClipCache(clipId);
	}
}

void CQuickTapImagePreviewWnd::ShutdownShared()
{
	if (s_shared != NULL)
	{
		s_shared->StopWorker();
		if (::IsWindow(s_shared->GetSafeHwnd()))
		{
			s_shared->DestroyWindow();
		}
		delete s_shared;
		s_shared = NULL;
	}
}

CQuickTapImagePreviewWnd::CQuickTapImagePreviewWnd()
	: m_ownerWnd(NULL)
	, m_anchorWnd(NULL)
	, m_pendingClipId(0)
	, m_rowScreenRect(0, 0, 0, 0)
	, m_requestSeq(0)
	, m_shownClipId(0)
	, m_dpi(96)
	, m_fontDpi(0)
	, m_cacheTick(0)
	, m_wakeEvent(NULL)
	, m_workerThread(NULL)
	, m_stopWorker(false)
	, m_hasPendingJob(false)
{
	::InitializeCriticalSection(&m_workerLock);
}

CQuickTapImagePreviewWnd::~CQuickTapImagePreviewWnd()
{
	StopWorker();
	ClearCache();
	::DeleteCriticalSection(&m_workerLock);
}

int CQuickTapImagePreviewWnd::ScaleDpi(int val) const
{
	return ::MulDiv(val, m_dpi, 96);
}

int CQuickTapImagePreviewWnd::QueryMonitorDpi(HMONITOR hMon, HWND fallbackWnd)
{
	if (hMon != NULL)
	{
		HMODULE hShcore = ::GetModuleHandle(_T("Shcore.dll"));
		if (hShcore == NULL)
			hShcore = ::LoadLibrary(_T("Shcore.dll"));
		if (hShcore != NULL)
		{
			typedef HRESULT(WINAPI* GetDpiForMonitorFn)(HMONITOR, int, UINT*, UINT*);
			GetDpiForMonitorFn fn = (GetDpiForMonitorFn)::GetProcAddress(hShcore, "GetDpiForMonitor");
			if (fn != NULL)
			{
				UINT dpiX = 0, dpiY = 0;
				if (SUCCEEDED(fn(hMon, 0 /* MDT_EFFECTIVE_DPI */, &dpiX, &dpiY)) && dpiX >= 72 && dpiX <= 480)
				{
					return (int)dpiX;
				}
			}
		}
	}

	if (fallbackWnd != NULL && ::IsWindow(fallbackWnd))
	{
		HMODULE hUser32 = ::GetModuleHandle(_T("USER32.dll"));
		if (hUser32 != NULL)
		{
			typedef UINT(WINAPI* GetDpiForWindowFn)(HWND);
			GetDpiForWindowFn fn = (GetDpiForWindowFn)::GetProcAddress(hUser32, "GetDpiForWindow");
			if (fn != NULL)
			{
				UINT dpi = fn(fallbackWnd);
				if (dpi >= 72 && dpi <= 480)
					return (int)dpi;
			}
		}
	}

	HDC hdcScreen = ::GetDC(NULL);
	int dpi = hdcScreen ? ::GetDeviceCaps(hdcScreen, LOGPIXELSX) : 96;
	if (hdcScreen)
		::ReleaseDC(NULL, hdcScreen);
	return (dpi >= 72 && dpi <= 480) ? dpi : 96;
}

void CQuickTapImagePreviewWnd::EnsureFontForDpi()
{
	if (m_fontCaption.GetSafeHandle() != NULL && m_fontDpi == m_dpi)
		return;

	if (m_fontCaption.GetSafeHandle() != NULL)
		m_fontCaption.DeleteObject();

	LOGFONT lf = {};
	lf.lfHeight = -ScaleDpi(11);
	lf.lfWeight = FW_NORMAL;
	lf.lfCharSet = DEFAULT_CHARSET;
	_tcscpy_s(lf.lfFaceName, _T("Microsoft YaHei UI"));
	m_fontCaption.CreateFontIndirect(&lf);
	m_fontDpi = m_dpi;
}

bool CQuickTapImagePreviewWnd::EnsureCreated()
{
	if (::IsWindow(m_hWnd))
		return true;

	WNDCLASS wc = {};
	if (!::GetClassInfo(AfxGetInstanceHandle(), QUICKTAP_PREVIEW_WND_CLASS, &wc))
	{
		wc.style = CS_HREDRAW | CS_VREDRAW | CS_DROPSHADOW;
		wc.lpfnWndProc = ::DefWindowProc;
		wc.hInstance = AfxGetInstanceHandle();
		wc.hCursor = ::LoadCursor(NULL, IDC_ARROW);
		wc.hbrBackground = NULL;
		wc.lpszClassName = QUICKTAP_PREVIEW_WND_CLASS;
		if (!::RegisterClass(&wc))
		{
			return false;
		}
	}

	DWORD exStyle = WS_EX_TOPMOST | WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE | WS_EX_TRANSPARENT;
	DWORD style = WS_POPUP;

	return CreateEx(exStyle, QUICKTAP_PREVIEW_WND_CLASS, _T("QuickTapImagePreview"), style,
		0, 0, 10, 10, NULL, NULL) != FALSE;
}

void CQuickTapImagePreviewWnd::ClearCache()
{
	for (std::unordered_map<int, QuickTapPreviewCacheEntry>::iterator it = m_cache.begin();
		it != m_cache.end(); ++it)
	{
		if (it->second.hPreview != NULL)
		{
			::DeleteObject(it->second.hPreview);
			it->second.hPreview = NULL;
		}
	}
	m_cache.clear();
	m_shownClipId = 0;
}

void CQuickTapImagePreviewWnd::InvalidateClipCache(int clipId)
{
	std::unordered_map<int, QuickTapPreviewCacheEntry>::iterator it = m_cache.find(clipId);
	if (it != m_cache.end())
	{
		if (it->second.hPreview != NULL)
		{
			::DeleteObject(it->second.hPreview);
		}
		m_cache.erase(it);
	}
	if (m_shownClipId == clipId)
	{
		HidePreview();
	}
}

void CQuickTapImagePreviewWnd::EvictCacheIfNeeded()
{
	size_t imgCount = 0;
	size_t negCount = 0;
	for (std::unordered_map<int, QuickTapPreviewCacheEntry>::const_iterator it = m_cache.begin();
		it != m_cache.end(); ++it)
	{
		if (it->second.hasImage && it->second.hPreview != NULL)
			imgCount++;
		else
			negCount++;
	}

	while (imgCount > MAX_IMAGE_CACHE)
	{
		std::unordered_map<int, QuickTapPreviewCacheEntry>::iterator oldest = m_cache.end();
		for (std::unordered_map<int, QuickTapPreviewCacheEntry>::iterator it = m_cache.begin();
			it != m_cache.end(); ++it)
		{
			if (!it->second.hasImage || it->second.hPreview == NULL || it->first == m_shownClipId)
				continue;
			if (oldest == m_cache.end() || it->second.lastUsed < oldest->second.lastUsed)
			{
				oldest = it;
			}
		}
		if (oldest == m_cache.end())
			break;
		::DeleteObject(oldest->second.hPreview);
		m_cache.erase(oldest);
		imgCount--;
	}

	while (negCount > MAX_NEGATIVE_CACHE)
	{
		std::unordered_map<int, QuickTapPreviewCacheEntry>::iterator oldest = m_cache.end();
		for (std::unordered_map<int, QuickTapPreviewCacheEntry>::iterator it = m_cache.begin();
			it != m_cache.end(); ++it)
		{
			if (it->second.hasImage && it->second.hPreview != NULL)
				continue;
			if (oldest == m_cache.end() || it->second.lastUsed < oldest->second.lastUsed)
			{
				oldest = it;
			}
		}
		if (oldest == m_cache.end())
			break;
		if (oldest->second.hPreview != NULL)
		{
			::DeleteObject(oldest->second.hPreview);
		}
		m_cache.erase(oldest);
		negCount--;
	}
}

void CQuickTapImagePreviewWnd::StartWorkerIfNeeded()
{
	if (m_workerThread != NULL)
		return;

	m_stopWorker = false;
	if (m_wakeEvent == NULL)
	{
		m_wakeEvent = ::CreateEvent(NULL, FALSE, FALSE, NULL);
	}
	if (m_wakeEvent != NULL)
	{
		m_workerThread = (HANDLE)::_beginthreadex(NULL, 0, &CQuickTapImagePreviewWnd::WorkerEntry, this, 0, NULL);
	}
}

void CQuickTapImagePreviewWnd::StopWorker()
{
	if (m_workerThread != NULL)
	{
		m_stopWorker = true;
		if (m_wakeEvent != NULL)
		{
			::SetEvent(m_wakeEvent);
		}
		::WaitForSingleObject(m_workerThread, 2000);
		::CloseHandle(m_workerThread);
		m_workerThread = NULL;
	}
	if (m_wakeEvent != NULL)
	{
		::CloseHandle(m_wakeEvent);
		m_wakeEvent = NULL;
	}

	::EnterCriticalSection(&m_workerLock);
	m_hasPendingJob = false;
	for (size_t i = 0; i < m_completedResults.size(); ++i)
	{
		if (m_completedResults[i].hPreview != NULL)
		{
			::DeleteObject(m_completedResults[i].hPreview);
		}
	}
	m_completedResults.clear();
	::LeaveCriticalSection(&m_workerLock);
}

unsigned __stdcall CQuickTapImagePreviewWnd::WorkerEntry(void* pParam)
{
	CQuickTapImagePreviewWnd* pThis = reinterpret_cast<CQuickTapImagePreviewWnd*>(pParam);
	if (pThis != NULL)
	{
		pThis->WorkerLoop();
	}
	return 0;
}

void CQuickTapImagePreviewWnd::WorkerLoop()
{
	while (!m_stopWorker)
	{
		QuickTapPreviewJob job;
		bool hasJob = false;

		::EnterCriticalSection(&m_workerLock);
		if (m_hasPendingJob)
		{
			job = m_latestJob;
			m_hasPendingJob = false;
			hasJob = true;
		}
		::LeaveCriticalSection(&m_workerLock);

		if (!hasJob)
		{
			::WaitForSingleObject(m_wakeEvent, INFINITE);
			continue;
		}

		if (m_stopWorker)
			break;

		QuickTapPreviewResult res = LoadPreviewBlocking(job);

		::EnterCriticalSection(&m_workerLock);
		if (m_stopWorker)
		{
			if (res.hPreview != NULL)
			{
				::DeleteObject(res.hPreview);
			}
			::LeaveCriticalSection(&m_workerLock);
			break;
		}
		m_completedResults.push_back(res);
		::LeaveCriticalSection(&m_workerLock);

		if (::IsWindow(m_hWnd))
		{
			::PostMessage(m_hWnd, WM_QUICKTAP_PREVIEW_READY, 0, 0);
		}
	}
}

bool CQuickTapImagePreviewWnd::IsSupportedImageFile(const CString& path)
{
	int dot = path.ReverseFind(_T('.'));
	if (dot < 0)
		return false;

	CString ext = path.Mid(dot).MakeLower();
	return ext == _T(".png") || ext == _T(".jpg") || ext == _T(".jpeg") ||
		ext == _T(".gif") || ext == _T(".bmp") || ext == _T(".ico") ||
		ext == _T(".tif") || ext == _T(".tiff");
}

bool CQuickTapImagePreviewWnd::ExtractFirstHDropPath(const void* pData, int dataLen, CString& outPath)
{
	outPath.Empty();
	if (pData == NULL || dataLen < (int)sizeof(DROPFILES))
		return false;

	const DROPFILES* pDrop = reinterpret_cast<const DROPFILES*>(pData);
	if (pDrop->pFiles >= (DWORD)dataLen)
		return false;

	const BYTE* pBase = reinterpret_cast<const BYTE*>(pData) + pDrop->pFiles;
	size_t remBytes = (size_t)(dataLen - pDrop->pFiles);

	if (pDrop->fWide)
	{
		const wchar_t* pStr = reinterpret_cast<const wchar_t*>(pBase);
		size_t maxChars = remBytes / sizeof(wchar_t);
		if (maxChars > 0 && pStr[0] != L'\0')
		{
			size_t len = wcsnlen(pStr, maxChars);
			if (len > 0)
			{
				outPath = CString(pStr, (int)len);
				return true;
			}
		}
	}
	else
	{
		const char* pStr = reinterpret_cast<const char*>(pBase);
		if (remBytes > 0 && pStr[0] != '\0')
		{
			size_t len = strnlen(pStr, remBytes);
			if (len > 0)
			{
				outPath = CString(CStringA(pStr, (int)len));
				return true;
			}
		}
	}

	return false;
}

QuickTapPreviewResult CQuickTapImagePreviewWnd::LoadPreviewBlocking(const QuickTapPreviewJob& job)
{
	QuickTapPreviewResult res;
	res.seq = job.seq;
	res.clipId = job.clipId;
	res.dpi = job.dpi;

	Gdiplus::Bitmap* pBmp = NULL;
	CString fileNameLabel;

	try
	{
		CString filePath = job.imageFilePath;

		if (filePath.IsEmpty() && job.clipId > 0)
		{
			// 1. Check clipboard image formats (PNG / CF_DIB)
			CppSQLite3Query q = theApp.m_db.execQueryEx(
				_T("SELECT strClipBoardFormat, ooData FROM Data WHERE lParentID = %d AND (strClipBoardFormat = 'PNG' OR strClipBoardFormat = 'CF_DIB') LIMIT 1"),
				job.clipId);
			if (!q.eof())
			{
				CString fmt = q.getStringField(_T("strClipBoardFormat"));
				int blobLen = 0;
				const unsigned char* pBlob = q.getBlobField(_T("ooData"), blobLen);
				if (pBlob != NULL && blobLen > 0)
				{
					HGLOBAL hMem = ::GlobalAlloc(GMEM_MOVEABLE, blobLen);
					if (hMem != NULL)
					{
						void* pDst = ::GlobalLock(hMem);
						if (pDst != NULL)
						{
							memcpy(pDst, pBlob, blobLen);
							::GlobalUnlock(hMem);
						}
						if (fmt.CompareNoCase(_T("PNG")) == 0)
						{
							pBmp = PNGImageHelper::GdipImageFromHGLOBAL(hMem);
						}
						else
						{
							pBmp = DIBImageHelper::GdipImageFromHGLOBAL(hMem);
						}
						::GlobalFree(hMem);
					}
				}
			}
			else
			{
				// 2. Fallback: check CF_HDROP for image file clip
				CppSQLite3Query qDrop = theApp.m_db.execQueryEx(
					_T("SELECT ooData FROM Data WHERE lParentID = %d AND strClipBoardFormat = 'CF_HDROP' LIMIT 1"),
					job.clipId);
				if (!qDrop.eof())
				{
					int blobLen = 0;
					const unsigned char* pBlob = qDrop.getBlobField(_T("ooData"), blobLen);
					CString firstPath;
					if (ExtractFirstHDropPath(pBlob, blobLen, firstPath) && IsSupportedImageFile(firstPath))
					{
						filePath = firstPath;
					}
				}
			}
		}

		if (pBmp == NULL && !filePath.IsEmpty() && IsSupportedImageFile(filePath))
		{
			DWORD attrs = ::GetFileAttributes(filePath);
			if (attrs != INVALID_FILE_ATTRIBUTES && (attrs & FILE_ATTRIBUTE_DIRECTORY) == 0)
			{
				Gdiplus::Bitmap* loaded = Gdiplus::Bitmap::FromFile(filePath);
				if (loaded != NULL && loaded->GetLastStatus() == Gdiplus::Ok)
				{
					pBmp = loaded;
					int slash = max(filePath.ReverseFind(_T('\\')), filePath.ReverseFind(_T('/')));
					fileNameLabel = (slash >= 0) ? filePath.Mid(slash + 1) : filePath;
				}
				else if (loaded != NULL)
				{
					delete loaded;
				}
			}
		}

		if (pBmp != NULL)
		{
			int srcW = (int)pBmp->GetWidth();
			int srcH = (int)pBmp->GetHeight();
			if (srcW > 0 && srcH > 0)
			{
				res.imgWidth = srcW;
				res.imgHeight = srcH;

				int maxW = max(120, job.maxImgW);
				int maxH = max(90, job.maxImgH);

				double scaleX = (double)maxW / (double)srcW;
				double scaleY = (double)maxH / (double)srcH;
				double scale = min(1.0, min(scaleX, scaleY));

				int dstW = max(1, (int)(srcW * scale + 0.5));
				int dstH = max(1, (int)(srcH * scale + 0.5));

				Gdiplus::Bitmap scaled(dstW, dstH, PixelFormat32bppPARGB);
				Gdiplus::Graphics g(&scaled);
				g.SetInterpolationMode(Gdiplus::InterpolationModeBilinear);
				g.DrawImage(pBmp, 0, 0, dstW, dstH);

				if (scaled.GetHBITMAP(Gdiplus::Color(0, 0, 0, 0), &res.hPreview) == Gdiplus::Ok)
				{
					res.hasImage = true;
					if (!fileNameLabel.IsEmpty())
					{
						res.caption.Format(_T("%d × %d  ·  %s"), srcW, srcH, (LPCTSTR)fileNameLabel);
					}
					else
					{
						res.caption.Format(_T("%d × %d"), srcW, srcH);
					}
				}
			}
			delete pBmp;
		}
	}
	catch (...)
	{
		if (pBmp != NULL)
		{
			delete pBmp;
		}
	}

	return res;
}

void CQuickTapImagePreviewWnd::ComputeMaxPreviewBox(const CRect& anchorRect, int& outMaxW, int& outMaxH) const
{
	CPoint ptCenter(anchorRect.CenterPoint());
	HMONITOR hMon = ::MonitorFromPoint(ptCenter, MONITOR_DEFAULTTONEAREST);
	MONITORINFO mi = {};
	mi.cbSize = sizeof(mi);
	CRect rcWork(0, 0, ::GetSystemMetrics(SM_CXSCREEN), ::GetSystemMetrics(SM_CYSCREEN));
	if (hMon != NULL && ::GetMonitorInfo(hMon, &mi))
	{
		rcWork = mi.rcWork;
	}

	int maxW = ScaleDpi(440);
	int maxH = ScaleDpi(320);
	int limitW = max(200, (int)(rcWork.Width() * 0.42));
	int limitH = max(160, (int)(rcWork.Height() * 0.55));
	outMaxW = min(maxW, limitW);
	outMaxH = min(maxH, limitH);
}

void CQuickTapImagePreviewWnd::RequestPreview(HWND ownerWnd, int clipId, const CString& imageFilePath,
	const CRect& rowScreenRect, HWND anchorWnd)
{
	if (ownerWnd == NULL || !::IsWindow(ownerWnd) || clipId <= 0)
	{
		HidePreview(ownerWnd);
		return;
	}

	if (!EnsureCreated())
		return;

	HWND effectiveAnchor = (anchorWnd != NULL && ::IsWindow(anchorWnd)) ? anchorWnd : ownerWnd;

	// If already showing this exact clip from the same owner, keep it steady without restarting timer
	if (m_ownerWnd == ownerWnd && m_pendingClipId == clipId &&
		m_shownClipId == clipId && ::IsWindowVisible(m_hWnd))
	{
		m_anchorWnd = effectiveAnchor;
		m_rowScreenRect = rowScreenRect;
		return;
	}

	// If already waiting on hover timer for this exact clip, just refresh anchor rect
	if (m_ownerWnd == ownerWnd && m_pendingClipId == clipId && m_pendingImageFilePath == imageFilePath)
	{
		m_anchorWnd = effectiveAnchor;
		m_rowScreenRect = rowScreenRect;
		return;
	}

	m_ownerWnd = ownerWnd;
	m_anchorWnd = effectiveAnchor;
	m_pendingClipId = clipId;
	m_pendingImageFilePath = imageFilePath;
	m_rowScreenRect = rowScreenRect;
	m_requestSeq++;

	// Fast negative-cache hit: hide any previous image immediately without waiting for timer
	std::unordered_map<int, QuickTapPreviewCacheEntry>::iterator it = m_cache.find(clipId);
	if (it != m_cache.end() && !it->second.hasImage)
	{
		it->second.lastUsed = ++m_cacheTick;
		KillTimer(TIMER_HOVER_DELAY);
		HideWindowOnly();
		return;
	}

	// If moving from one image to another while preview is already open, hide stale preview during debounce
	if (::IsWindowVisible(m_hWnd) && m_shownClipId != clipId)
	{
		HideWindowOnly();
	}

	KillTimer(TIMER_HOVER_DELAY);
	SetTimer(TIMER_HOVER_DELAY, HOVER_DELAY_MS, NULL);
}

void CQuickTapImagePreviewWnd::HideWindowOnly()
{
	m_shownClipId = 0;
	if (::IsWindow(m_hWnd) && ::IsWindowVisible(m_hWnd))
	{
		ShowWindow(SW_HIDE);
	}
}

void CQuickTapImagePreviewWnd::HidePreview(HWND ownerWnd)
{
	if (ownerWnd != NULL && m_ownerWnd != NULL && m_ownerWnd != ownerWnd)
	{
		return;
	}

	m_requestSeq++;
	m_pendingClipId = 0;
	m_pendingImageFilePath.Empty();
	m_ownerWnd = NULL;
	m_anchorWnd = NULL;

	if (::IsWindow(m_hWnd))
	{
		KillTimer(TIMER_HOVER_DELAY);
	}
	HideWindowOnly();
}

bool CQuickTapImagePreviewWnd::IsOwnerStillHovered() const
{
	if (m_ownerWnd == NULL || !::IsWindow(m_ownerWnd) || !::IsWindowVisible(m_ownerWnd))
		return false;

	CRect rcOwner;
	if (!::GetWindowRect(m_ownerWnd, &rcOwner))
		return false;

	CPoint ptCursor;
	if (!::GetCursorPos(&ptCursor))
		return false;

	return rcOwner.PtInRect(ptCursor) != FALSE;
}

void CQuickTapImagePreviewWnd::OnTimer(UINT_PTR nIDEvent)
{
	if (nIDEvent != TIMER_HOVER_DELAY)
	{
		CWnd::OnTimer(nIDEvent);
		return;
	}

	KillTimer(TIMER_HOVER_DELAY);

	if (m_pendingClipId <= 0 || !IsOwnerStillHovered())
	{
		HideWindowOnly();
		return;
	}

	CRect rcAnchor;
	HWND anchor = (m_anchorWnd != NULL && ::IsWindow(m_anchorWnd)) ? m_anchorWnd : m_ownerWnd;
	if (!::GetWindowRect(anchor, &rcAnchor))
	{
		HideWindowOnly();
		return;
	}

	HMONITOR hMon = ::MonitorFromPoint(rcAnchor.CenterPoint(), MONITOR_DEFAULTTONEAREST);
	m_dpi = QueryMonitorDpi(hMon, m_hWnd);
	EnsureFontForDpi();

	std::unordered_map<int, QuickTapPreviewCacheEntry>::iterator it = m_cache.find(m_pendingClipId);
	if (it != m_cache.end())
	{
		it->second.lastUsed = ++m_cacheTick;
		if (!it->second.hasImage)
		{
			HideWindowOnly();
			return;
		}
		if (it->second.dpi == m_dpi && it->second.hPreview != NULL)
		{
			m_shownClipId = m_pendingClipId;
			ShowEntry(it->second);
			return;
		}
	}

	int maxW = 0, maxH = 0;
	ComputeMaxPreviewBox(rcAnchor, maxW, maxH);

	StartWorkerIfNeeded();
	::EnterCriticalSection(&m_workerLock);
	m_latestJob.seq = m_requestSeq;
	m_latestJob.clipId = m_pendingClipId;
	m_latestJob.dpi = m_dpi;
	m_latestJob.maxImgW = maxW;
	m_latestJob.maxImgH = maxH;
	m_latestJob.imageFilePath = m_pendingImageFilePath;
	m_hasPendingJob = true;
	::LeaveCriticalSection(&m_workerLock);

	if (m_wakeEvent != NULL)
	{
		::SetEvent(m_wakeEvent);
	}
}

LRESULT CQuickTapImagePreviewWnd::OnPreviewReady(WPARAM /*wParam*/, LPARAM /*lParam*/)
{
	std::vector<QuickTapPreviewResult> results;
	::EnterCriticalSection(&m_workerLock);
	results.swap(m_completedResults);
	::LeaveCriticalSection(&m_workerLock);

	if (results.empty())
		return 0;

	bool shouldShowLatest = false;
	int clipToShow = 0;

	for (size_t i = 0; i < results.size(); ++i)
	{
		const QuickTapPreviewResult& r = results[i];
		QuickTapPreviewCacheEntry& entry = m_cache[r.clipId];
		if (entry.hPreview != NULL)
		{
			::DeleteObject(entry.hPreview);
			entry.hPreview = NULL;
		}

		entry.dpi = r.dpi;
		entry.imgWidth = r.imgWidth;
		entry.imgHeight = r.imgHeight;
		entry.hPreview = r.hPreview;
		entry.caption = r.caption;
		entry.hasImage = r.hasImage;
		entry.lastUsed = ++m_cacheTick;

		if (r.seq == m_requestSeq && r.clipId == m_pendingClipId && r.hasImage && r.hPreview != NULL)
		{
			shouldShowLatest = true;
			clipToShow = r.clipId;
		}
	}

	EvictCacheIfNeeded();

	if (shouldShowLatest && IsOwnerStillHovered())
	{
		std::unordered_map<int, QuickTapPreviewCacheEntry>::const_iterator it = m_cache.find(clipToShow);
		if (it != m_cache.end() && it->second.hPreview != NULL)
		{
			m_shownClipId = clipToShow;
			ShowEntry(it->second);
		}
	}

	return 0;
}

void CQuickTapImagePreviewWnd::ShowEntry(const QuickTapPreviewCacheEntry& entry)
{
	if (entry.hPreview == NULL || !::IsWindow(m_hWnd))
		return;

	BITMAP bm = {};
	if (::GetObject(entry.hPreview, sizeof(bm), &bm) <= 0 || bm.bmWidth <= 0 || bm.bmHeight <= 0)
		return;

	HWND anchor = (m_anchorWnd != NULL && ::IsWindow(m_anchorWnd)) ? m_anchorWnd : m_ownerWnd;
	CRect rcAnchor;
	if (anchor == NULL || !::GetWindowRect(anchor, &rcAnchor))
		return;

	HMONITOR hMon = ::MonitorFromPoint(rcAnchor.CenterPoint(), MONITOR_DEFAULTTONEAREST);
	MONITORINFO mi = {};
	mi.cbSize = sizeof(mi);
	CRect rcWork(0, 0, ::GetSystemMetrics(SM_CXSCREEN), ::GetSystemMetrics(SM_CYSCREEN));
	if (hMon != NULL && ::GetMonitorInfo(hMon, &mi))
	{
		rcWork = mi.rcWork;
	}

	m_dpi = QueryMonitorDpi(hMon, m_hWnd);
	EnsureFontForDpi();

	int pad = ScaleDpi(8);
	int captionH = ScaleDpi(20);
	int minW = ScaleDpi(120);
	int winW = max(minW, bm.bmWidth + pad * 2);
	int winH = bm.bmHeight + pad * 2 + captionH;
	int gap = ScaleDpi(8);

	// Prefer right side of the anchor window; fall back to left side if not enough space
	int x = rcAnchor.right + gap;
	if (x + winW > rcWork.right - 4)
	{
		int leftX = rcAnchor.left - gap - winW;
		if (leftX >= rcWork.left + 4)
		{
			x = leftX;
		}
		else
		{
			// Pick whichever side has more room and clamp inside work area
			int spaceRight = rcWork.right - rcAnchor.right;
			int spaceLeft = rcAnchor.left - rcWork.left;
			x = (spaceRight >= spaceLeft) ? (rcWork.right - winW - 4) : (rcWork.left + 4);
		}
	}
	if (x < rcWork.left + 4)
		x = rcWork.left + 4;

	int y = m_rowScreenRect.top - pad;
	if (y + winH > rcWork.bottom - 4)
		y = rcWork.bottom - winH - 4;
	if (y < rcWork.top + 4)
		y = rcWork.top + 4;

	SetWindowPos(&wndTopMost, x, y, winW, winH, SWP_NOACTIVATE | SWP_SHOWWINDOW);
	Invalidate(FALSE);
}

BOOL CQuickTapImagePreviewWnd::OnEraseBkgnd(CDC* /*pDC*/)
{
	return TRUE;
}

int CQuickTapImagePreviewWnd::OnMouseActivate(CWnd* /*pDesktopWnd*/, UINT /*nHitTest*/, UINT /*message*/)
{
	return MA_NOACTIVATE;
}

void CQuickTapImagePreviewWnd::OnDestroy()
{
	KillTimer(TIMER_HOVER_DELAY);
	StopWorker();
	ClearCache();
	CWnd::OnDestroy();
}

void CQuickTapImagePreviewWnd::OnPaint()
{
	CPaintDC dc(this);
	CRect rc;
	GetClientRect(&rc);

	CDC memDC;
	memDC.CreateCompatibleDC(&dc);
	CBitmap bmp;
	bmp.CreateCompatibleBitmap(&dc, rc.Width(), rc.Height());
	CBitmap* pOldBmp = memDC.SelectObject(&bmp);

	// Clean light card background and subtle border
	memDC.FillSolidRect(&rc, RGB(250, 250, 252));
	CBrush borderBrush(RGB(195, 202, 214));
	memDC.FrameRect(&rc, &borderBrush);

	std::unordered_map<int, QuickTapPreviewCacheEntry>::const_iterator it = m_cache.find(m_shownClipId);
	if (it != m_cache.end() && it->second.hPreview != NULL)
	{
		BITMAP bm = {};
		if (::GetObject(it->second.hPreview, sizeof(bm), &bm) > 0 && bm.bmWidth > 0 && bm.bmHeight > 0)
		{
			int pad = ScaleDpi(8);
			int captionH = ScaleDpi(20);
			int contentW = rc.Width() - pad * 2;
			int imgX = pad + max(0, (contentW - bm.bmWidth) / 2);
			int imgY = pad;

			CRect rcImg(imgX, imgY, imgX + bm.bmWidth, imgY + bm.bmHeight);

			// Subtle checkerboard behind image so transparent PNGs look crisp
			int tile = max(6, ScaleDpi(8));
			for (int cy = rcImg.top; cy < rcImg.bottom; cy += tile)
			{
				for (int cx = rcImg.left; cx < rcImg.right; cx += tile)
				{
					bool odd = (((cx - rcImg.left) / tile) + ((cy - rcImg.top) / tile)) % 2 != 0;
					CRect rcTile(cx, cy, min(cx + tile, rcImg.right), min(cy + tile, rcImg.bottom));
					memDC.FillSolidRect(&rcTile, odd ? RGB(236, 238, 242) : RGB(248, 249, 251));
				}
			}

			CDC imgDC;
			imgDC.CreateCompatibleDC(&memDC);
			HGDIOBJ oldImg = imgDC.SelectObject(it->second.hPreview);

			BLENDFUNCTION bf = {};
			bf.BlendOp = AC_SRC_OVER;
			bf.SourceConstantAlpha = 255;
			bf.AlphaFormat = AC_SRC_ALPHA;
			if (!::AlphaBlend(memDC.GetSafeHdc(), imgX, imgY, bm.bmWidth, bm.bmHeight,
				imgDC.GetSafeHdc(), 0, 0, bm.bmWidth, bm.bmHeight, bf))
			{
				memDC.BitBlt(imgX, imgY, bm.bmWidth, bm.bmHeight, &imgDC, 0, 0, SRCCOPY);
			}
			imgDC.SelectObject(oldImg);

			// Thin inner frame around image
			CRect rcImgBorder(rcImg.left - 1, rcImg.top - 1, rcImg.right + 1, rcImg.bottom + 1);
			CBrush imgFrame(RGB(222, 226, 234));
			memDC.FrameRect(&rcImgBorder, &imgFrame);

			// Caption bar with dimensions / filename
			CRect rcCap(pad, rc.bottom - captionH - ScaleDpi(2), rc.right - pad, rc.bottom - ScaleDpi(2));
			memDC.SetBkMode(TRANSPARENT);
			CFont* pOldFont = memDC.SelectObject(&m_fontCaption);
			memDC.SetTextColor(RGB(100, 108, 122));
			memDC.DrawText(it->second.caption, &rcCap, DT_CENTER | DT_VCENTER | DT_SINGLELINE | DT_END_ELLIPSIS | DT_NOPREFIX);
			memDC.SelectObject(pOldFont);
		}
	}

	dc.BitBlt(0, 0, rc.Width(), rc.Height(), &memDC, 0, 0, SRCCOPY);
	memDC.SelectObject(pOldBmp);
}
