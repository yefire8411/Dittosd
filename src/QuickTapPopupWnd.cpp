#include "stdafx.h"
#include "CP_Main.h"
#include "QuickTapPopupWnd.h"
#include "QuickTapImagePreviewWnd.h"
#include "ProcessPaste.h"
#include "SpecialPasteOptions.h"
#include "ImageHelper.h"
#include <imm.h>
#include <shlobj.h>
#include <process.h>
#include <algorithm>

#ifndef IMC_GETOPENSTATUS
#define IMC_GETOPENSTATUS 0x0005
#endif

#pragma comment(lib, "imm32.lib")

static const TCHAR* QUICKTAP_WND_CLASS = _T("DittosdQuickTapPopupWnd");

BEGIN_MESSAGE_MAP(CQuickTapPopupWnd, CWnd)
	ON_WM_PAINT()
	ON_WM_ERASEBKGND()
	ON_WM_MOUSEACTIVATE()
	ON_WM_MOUSEMOVE()
	ON_WM_MOUSELEAVE()
	ON_WM_LBUTTONDOWN()
	ON_WM_MOUSEWHEEL()
	ON_WM_DESTROY()
	ON_MESSAGE(WM_QUICKTAP_THUMB_READY, OnThumbReady)
END_MESSAGE_MAP()

CQuickTapPopupWnd::CQuickTapPopupWnd()
	: m_thumbCacheTick(0)
	, m_thumbWakeEvent(NULL)
	, m_thumbThread(NULL)
	, m_stopThumbThread(false)
	, m_itemsPerPage(9)
	, m_currentPage(0)
	, m_selectedIndex(0)
	, m_hoverIndex(-1)
	, m_hoverSearchBtn(false)
	, m_trackingMouseLeave(false)
	, m_rcSearchBtn(0, 0, 0, 0)
	, m_triggerKey(QT_KEY_BACKTICK)
	, m_targetHwnd(NULL)
	, m_pHook(NULL)
	, m_dpi(96)
	, m_fontDpi(0)
{
	::InitializeCriticalSection(&m_thumbLock);
}

CQuickTapPopupWnd::~CQuickTapPopupWnd()
{
	StopThumbThread();
	ClearItems();
	ClearThumbCache();
	::DeleteCriticalSection(&m_thumbLock);
}

void CQuickTapPopupWnd::ClearItems()
{
	m_items.clear();
}

void CQuickTapPopupWnd::ClearThumbCache()
{
	for (std::unordered_map<int, QuickTapThumbCacheEntry>::iterator it = m_thumbCache.begin();
		it != m_thumbCache.end(); ++it)
	{
		if (it->second.hThumb != NULL)
		{
			::DeleteObject(it->second.hThumb);
			it->second.hThumb = NULL;
		}
	}
	m_thumbCache.clear();
}

void CQuickTapPopupWnd::EvictThumbCacheIfNeeded()
{
	while (m_thumbCache.size() > MAX_THUMB_CACHE)
	{
		std::unordered_map<int, QuickTapThumbCacheEntry>::iterator oldest = m_thumbCache.end();
		for (std::unordered_map<int, QuickTapThumbCacheEntry>::iterator it = m_thumbCache.begin();
			it != m_thumbCache.end(); ++it)
		{
			if (oldest == m_thumbCache.end() || it->second.lastUsed < oldest->second.lastUsed)
			{
				oldest = it;
			}
		}
		if (oldest == m_thumbCache.end())
			break;
		if (oldest->second.hThumb != NULL)
		{
			::DeleteObject(oldest->second.hThumb);
		}
		m_thumbCache.erase(oldest);
	}
}

HBITMAP CQuickTapPopupWnd::FindCachedThumbnail(int clipId) const
{
	std::unordered_map<int, QuickTapThumbCacheEntry>::const_iterator it = m_thumbCache.find(clipId);
	if (it != m_thumbCache.end())
	{
		return it->second.hThumb;
	}
	return NULL;
}

void CQuickTapPopupWnd::StartThumbThreadIfNeeded()
{
	if (m_thumbThread != NULL)
		return;

	m_stopThumbThread = false;
	if (m_thumbWakeEvent == NULL)
	{
		m_thumbWakeEvent = ::CreateEvent(NULL, FALSE, FALSE, NULL);
	}
	if (m_thumbWakeEvent != NULL)
	{
		m_thumbThread = (HANDLE)::_beginthreadex(NULL, 0, &CQuickTapPopupWnd::ThumbWorkerEntry, this, 0, NULL);
	}
}

void CQuickTapPopupWnd::StopThumbThread()
{
	if (m_thumbThread != NULL)
	{
		m_stopThumbThread = true;
		if (m_thumbWakeEvent != NULL)
		{
			::SetEvent(m_thumbWakeEvent);
		}
		::WaitForSingleObject(m_thumbThread, 2000);
		::CloseHandle(m_thumbThread);
		m_thumbThread = NULL;
	}
	if (m_thumbWakeEvent != NULL)
	{
		::CloseHandle(m_thumbWakeEvent);
		m_thumbWakeEvent = NULL;
	}

	::EnterCriticalSection(&m_thumbLock);
	m_pendingThumbJobs.clear();
	m_inFlightThumbIds.clear();
	for (size_t i = 0; i < m_completedThumbs.size(); ++i)
	{
		if (m_completedThumbs[i].hThumb != NULL)
		{
			::DeleteObject(m_completedThumbs[i].hThumb);
		}
	}
	m_completedThumbs.clear();
	::LeaveCriticalSection(&m_thumbLock);
}

unsigned __stdcall CQuickTapPopupWnd::ThumbWorkerEntry(void* pParam)
{
	CQuickTapPopupWnd* pThis = reinterpret_cast<CQuickTapPopupWnd*>(pParam);
	if (pThis != NULL)
	{
		pThis->ThumbWorkerLoop();
	}
	return 0;
}

void CQuickTapPopupWnd::ThumbWorkerLoop()
{
	while (!m_stopThumbThread)
	{
		QuickTapThumbJob job = {};
		bool hasJob = false;

		::EnterCriticalSection(&m_thumbLock);
		if (!m_pendingThumbJobs.empty())
		{
			job = m_pendingThumbJobs.front();
			m_pendingThumbJobs.pop_front();
			hasJob = true;
		}
		::LeaveCriticalSection(&m_thumbLock);

		if (!hasJob)
		{
			::WaitForSingleObject(m_thumbWakeEvent, INFINITE);
			continue;
		}

		if (m_stopThumbThread)
			break;

		QuickTapThumbResult res = LoadThumbnailBlocking(job);

		::EnterCriticalSection(&m_thumbLock);
		m_inFlightThumbIds.erase(job.clipId);
		if (m_stopThumbThread)
		{
			if (res.hThumb != NULL)
			{
				::DeleteObject(res.hThumb);
			}
			::LeaveCriticalSection(&m_thumbLock);
			break;
		}
		m_completedThumbs.push_back(res);
		::LeaveCriticalSection(&m_thumbLock);

		if (::IsWindow(m_hWnd))
		{
			::PostMessage(m_hWnd, WM_QUICKTAP_THUMB_READY, 0, 0);
		}
	}
}

int CQuickTapPopupWnd::ScaleDpi(int val) const
{
	return ::MulDiv(val, m_dpi, 96);
}

bool CQuickTapPopupWnd::CreatePopup(CWnd* pParent)
{
	WNDCLASS wc = {};
	if (!::GetClassInfo(AfxGetInstanceHandle(), QUICKTAP_WND_CLASS, &wc))
	{
		wc.style = CS_HREDRAW | CS_VREDRAW | CS_DROPSHADOW;
		wc.lpfnWndProc = ::DefWindowProc;
		wc.hInstance = AfxGetInstanceHandle();
		wc.hCursor = ::LoadCursor(NULL, IDC_ARROW);
		wc.hbrBackground = NULL;
		wc.lpszClassName = QUICKTAP_WND_CLASS;
		if (!::RegisterClass(&wc))
		{
			return false;
		}
	}

	DWORD exStyle = WS_EX_TOPMOST | WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE;
	DWORD style = WS_POPUP;

	BOOL ok = CreateEx(exStyle, QUICKTAP_WND_CLASS, _T("QuickTap"), style,
		0, 0, 10, 10, pParent ? pParent->GetSafeHwnd() : NULL, NULL);
	return ok != FALSE;
}

bool CQuickTapPopupWnd::IsPopupVisible() const
{
	return (::IsWindow(m_hWnd) && ::IsWindowVisible(m_hWnd));
}

int CQuickTapPopupWnd::ItemsPerPage() const
{
	return (m_itemsPerPage >= 5 && m_itemsPerPage <= 9) ? m_itemsPerPage : 9;
}

int CQuickTapPopupWnd::PageCount() const
{
	if (m_items.empty())
		return 1;
	int perPage = ItemsPerPage();
	return ((int)m_items.size() + perPage - 1) / perPage;
}

int CQuickTapPopupWnd::CurrentPageItemCount() const
{
	int perPage = ItemsPerPage();
	int start = m_currentPage * perPage;
	if (start >= (int)m_items.size())
		return 0;
	int rem = (int)m_items.size() - start;
	return rem > perPage ? perPage : rem;
}

bool CQuickTapPopupWnd::IsImageFileExtension(const CString& path)
{
	int dot = path.ReverseFind(_T('.'));
	if (dot < 0)
		return false;

	CString ext = path.Mid(dot).MakeLower();
	return ext == _T(".png") || ext == _T(".jpg") || ext == _T(".jpeg") ||
		ext == _T(".gif") || ext == _T(".bmp") || ext == _T(".webp") ||
		ext == _T(".ico") || ext == _T(".svg") || ext == _T(".tif") ||
		ext == _T(".tiff") || ext == _T(".avif") || ext == _T(".heic");
}

bool CQuickTapPopupWnd::ParseHDropPaths(const void* pData, int dataLen, std::vector<CString>& outPaths)
{
	outPaths.clear();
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
		size_t pos = 0;
		while (pos < maxChars && pStr[pos] != L'\0')
		{
			size_t len = wcsnlen(pStr + pos, maxChars - pos);
			if (len == 0)
				break;
			outPaths.push_back(CString(pStr + pos, (int)len));
			pos += len + 1;
		}
	}
	else
	{
		const char* pStr = reinterpret_cast<const char*>(pBase);
		size_t pos = 0;
		while (pos < remBytes && pStr[pos] != '\0')
		{
			size_t len = strnlen(pStr + pos, remBytes - pos);
			if (len == 0)
				break;
			outPaths.push_back(CString(CStringA(pStr + pos, (int)len)));
			pos += len + 1;
		}
	}

	return !outPaths.empty();
}

CString CQuickTapPopupWnd::CompressDisplayText(const CString& text)
{
	CString out;
	out.Preallocate(min(text.GetLength(), 160));

	bool prevSpace = false;
	int len = text.GetLength();
	for (int i = 0; i < len && out.GetLength() < 120; ++i)
	{
		TCHAR ch = text[i];
		if (ch == _T('\r') || ch == _T('\n') || ch == _T('\t'))
		{
			ch = _T(' ');
		}
		if (ch == _T(' '))
		{
			if (!out.IsEmpty() && !prevSpace)
			{
				out.AppendChar(_T(' '));
				prevSpace = true;
			}
		}
		else
		{
			out.AppendChar(ch);
			prevSpace = false;
		}
	}
	out.Trim();
	return out;
}

void CQuickTapPopupWnd::LoadItems()
{
	ClearItems();
	m_itemsPerPage = (int)CGetSetOptions::GetQuickTapItemsPerPage();
	m_currentPage = 0;
	m_selectedIndex = 0;
	m_hoverIndex = -1;
	m_hoverSearchBtn = false;

	const BOOL textAndImageOnly = CGetSetOptions::GetQuickTapTextAndImageOnly();
	const int maxItems = ItemsPerPage() * MAX_PAGES;

	try
	{
		struct RawClipRow
		{
			int clipId;
			CString mText;
			__int64 dateCopied;
			__int64 datePasted;
		};

		std::vector<RawClipRow> rawRows;
		rawRows.reserve(160);
		CString idList;
		idList.Preallocate(1024);

		CppSQLite3Query q = theApp.m_db.execQuery(
			_T("SELECT lID, mText, lDate, lastPasteDate FROM Main WHERE bIsGroup = 0 ORDER BY clipOrder DESC LIMIT 160"));

		while (!q.eof())
		{
			RawClipRow row;
			row.clipId = q.getIntField(_T("lID"));
			row.mText = q.getStringField(_T("mText"));
			row.dateCopied = q.getInt64Field(_T("lDate"));
			row.datePasted = q.getInt64Field(_T("lastPasteDate"));

			if (!idList.IsEmpty())
			{
				idList.AppendChar(_T(','));
			}
			CString idStr;
			idStr.Format(_T("%d"), row.clipId);
			idList.Append(idStr);

			rawRows.push_back(row);
			q.nextRow();
		}

		// Batch-query clipboard formats for all candidate clips in 1 query (eliminates N+1 SQLite queries)
		static const unsigned char FMT_IMAGE = 1;
		static const unsigned char FMT_HDROP = 2;
		static const unsigned char FMT_TEXT  = 4;
		std::unordered_map<int, unsigned char> formatFlags;
		formatFlags.reserve(rawRows.size() * 2);

		if (!idList.IsEmpty())
		{
			try
			{
				CString fmtSql;
				fmtSql.Format(_T("SELECT lParentID, strClipBoardFormat FROM Data WHERE lParentID IN (%s)"), (LPCTSTR)idList);
				CppSQLite3Query qFmt = theApp.m_db.execQuery(fmtSql);
				while (!qFmt.eof())
				{
					int parentId = qFmt.getIntField(_T("lParentID"));
					CString fmt = qFmt.getStringField(_T("strClipBoardFormat"));
					if (fmt.CompareNoCase(_T("CF_DIB")) == 0 || fmt.CompareNoCase(_T("PNG")) == 0)
					{
						formatFlags[parentId] |= FMT_IMAGE;
					}
					else if (fmt.CompareNoCase(_T("CF_HDROP")) == 0)
					{
						formatFlags[parentId] |= FMT_HDROP;
					}
					else if (fmt.CompareNoCase(_T("CF_UNICODETEXT")) == 0 || fmt.CompareNoCase(_T("CF_TEXT")) == 0)
					{
						formatFlags[parentId] |= FMT_TEXT;
					}
					qFmt.nextRow();
				}
			}
			catch (...)
			{
			}
		}

		for (size_t r = 0; r < rawRows.size() && (int)m_items.size() < maxItems; ++r)
		{
			const RawClipRow& row = rawRows[r];
			const int clipId = row.clipId;
			const CString& mText = row.mText;

			unsigned char flags = 0;
			std::unordered_map<int, unsigned char>::const_iterator itFmt = formatFlags.find(clipId);
			if (itFmt != formatFlags.end())
			{
				flags = itFmt->second;
			}

			const bool hasImage = (flags & FMT_IMAGE) != 0;
			const bool hasHDrop = (flags & FMT_HDROP) != 0;
			const bool hasText  = (flags & FMT_TEXT)  != 0;

			QuickTapItem item;
			item.clipId = clipId;
			item.wasPasted = (row.dateCopied != row.datePasted);

			if (hasHDrop)
			{
				std::vector<CString> paths;
				try
				{
					CppSQLite3Query qDrop = theApp.m_db.execQueryEx(
						_T("SELECT ooData FROM Data WHERE lParentID = %d AND strClipBoardFormat = 'CF_HDROP' LIMIT 1"),
						clipId);
					if (!qDrop.eof())
					{
						int blobLen = 0;
						const unsigned char* pBlob = qDrop.getBlobField(_T("ooData"), blobLen);
						ParseHDropPaths(pBlob, blobLen, paths);
					}
				}
				catch (...)
				{
				}

				bool allImages = !paths.empty();
				for (size_t i = 0; i < paths.size(); ++i)
				{
					if (!IsImageFileExtension(paths[i]))
					{
						allImages = false;
						break;
					}
				}

				if (allImages)
				{
					item.kind = QT_ITEM_IMAGE_FILE;
					item.badgeText = _T("图");
					CString firstPath = paths[0];
					item.imageFilePath = firstPath;
					int slash = max(firstPath.ReverseFind(_T('\\')), firstPath.ReverseFind(_T('/')));
					CString fileName = (slash >= 0) ? firstPath.Mid(slash + 1) : firstPath;
					if (paths.size() > 1)
					{
						item.displayText.Format(_T("%s (+%d)"), (LPCTSTR)fileName, (int)paths.size() - 1);
					}
					else
					{
						item.displayText = fileName;
					}
				}
				else
				{
					if (textAndImageOnly)
					{
						continue;
					}
					item.kind = QT_ITEM_FILE;
					item.badgeText = _T("件");
					if (!paths.empty())
					{
						CString firstPath = paths[0];
						int slash = max(firstPath.ReverseFind(_T('\\')), firstPath.ReverseFind(_T('/')));
						CString fileName = (slash >= 0) ? firstPath.Mid(slash + 1) : firstPath;
						if (paths.size() > 1)
						{
							item.displayText.Format(_T("%s (+%d)"), (LPCTSTR)fileName, (int)paths.size() - 1);
						}
						else
						{
							item.displayText = fileName;
						}
					}
					else
					{
						item.displayText = CompressDisplayText(mText);
					}
				}
			}
			else if (hasImage && !hasText)
			{
				item.kind = QT_ITEM_IMAGE;
				item.badgeText = _T("图");
				item.displayText = _T("[图片]");
			}
			else if (hasImage && mText.IsEmpty())
			{
				item.kind = QT_ITEM_IMAGE;
				item.badgeText = _T("图");
				item.displayText = _T("[图片]");
			}
			else
			{
				item.kind = QT_ITEM_TEXT;
				item.badgeText = _T("文");
				item.displayText = CompressDisplayText(mText);
				if (item.displayText.IsEmpty())
				{
					item.displayText = _T("(空白文本)");
				}
			}

			m_items.push_back(item);
		}
	}
	catch (CppSQLite3Exception& e)
	{
		Log(StrF(_T("QuickTap LoadItems SQLite error: %s"), e.errorMessage()));
	}
}

QuickTapThumbResult CQuickTapPopupWnd::LoadThumbnailBlocking(const QuickTapThumbJob& job)
{
	QuickTapThumbResult res = {};
	res.clipId = job.clipId;
	res.dpi = job.dpi;

	try
	{
		CppSQLite3Query q = theApp.m_db.execQueryEx(
			_T("SELECT strClipBoardFormat, ooData FROM Data WHERE lParentID = %d AND (strClipBoardFormat = 'PNG' OR strClipBoardFormat = 'CF_DIB') LIMIT 1"),
			job.clipId);
		if (q.eof())
			return res;

		CString fmt = q.getStringField(_T("strClipBoardFormat"));
		int blobLen = 0;
		const unsigned char* pBlob = q.getBlobField(_T("ooData"), blobLen);
		if (pBlob == NULL || blobLen <= 0)
			return res;

		HGLOBAL hMem = ::GlobalAlloc(GMEM_MOVEABLE, blobLen);
		if (hMem == NULL)
			return res;
		void* pDst = ::GlobalLock(hMem);
		if (pDst != NULL)
		{
			memcpy(pDst, pBlob, blobLen);
			::GlobalUnlock(hMem);
		}

		Gdiplus::Bitmap* pBmp = NULL;
		if (fmt.CompareNoCase(_T("PNG")) == 0)
		{
			pBmp = PNGImageHelper::GdipImageFromHGLOBAL(hMem);
		}
		else
		{
			pBmp = DIBImageHelper::GdipImageFromHGLOBAL(hMem);
		}
		::GlobalFree(hMem);

		if (pBmp != NULL)
		{
			res.imgWidth = (int)pBmp->GetWidth();
			res.imgHeight = (int)pBmp->GetHeight();
			if (res.imgWidth > 0 && res.imgHeight > 0)
			{
				int thumbH = max(12, job.thumbH);
				int maxThumbW = max(thumbH, job.maxThumbW);
				int thumbW = max(thumbH, min(maxThumbW, (int)((double)res.imgWidth * thumbH / res.imgHeight)));
				Gdiplus::Bitmap scaled(thumbW, thumbH, PixelFormat32bppPARGB);
				Gdiplus::Graphics g(&scaled);
				g.SetInterpolationMode(Gdiplus::InterpolationModeBilinear);
				g.DrawImage(pBmp, 0, 0, thumbW, thumbH);
				if (scaled.GetHBITMAP(Gdiplus::Color(0, 0, 0, 0), &res.hThumb) == Gdiplus::Ok)
				{
					res.ok = true;
				}
			}
			delete pBmp;
		}
	}
	catch (...)
	{
	}

	return res;
}

void CQuickTapPopupWnd::EnsureCurrentPageThumbnails()
{
	int start = m_currentPage * ItemsPerPage();
	int count = CurrentPageItemCount();
	int thumbH = ScaleDpi(20);
	int maxThumbW = ScaleDpi(44);
	bool queuedAny = false;

	for (int i = 0; i < count; ++i)
	{
		QuickTapItem& item = m_items[start + i];
		if (item.kind != QT_ITEM_IMAGE)
			continue;

		std::unordered_map<int, QuickTapThumbCacheEntry>::iterator it = m_thumbCache.find(item.clipId);
		if (it != m_thumbCache.end() && (it->second.failed || it->second.dpi == m_dpi))
		{
			it->second.lastUsed = ++m_thumbCacheTick;
			if (!it->second.failed && it->second.imgWidth > 0 && it->second.imgHeight > 0)
			{
				item.imgWidth = it->second.imgWidth;
				item.imgHeight = it->second.imgHeight;
				item.displayText.Format(_T("[图片] %d × %d"), item.imgWidth, item.imgHeight);
			}
			continue;
		}

		// Apply cached dimensions immediately even if DPI changed and we're re-rendering in background
		if (it != m_thumbCache.end() && !it->second.failed && it->second.imgWidth > 0 && it->second.imgHeight > 0)
		{
			item.imgWidth = it->second.imgWidth;
			item.imgHeight = it->second.imgHeight;
			item.displayText.Format(_T("[图片] %d × %d"), item.imgWidth, item.imgHeight);
		}

		StartThumbThreadIfNeeded();
		::EnterCriticalSection(&m_thumbLock);
		if (m_inFlightThumbIds.find(item.clipId) == m_inFlightThumbIds.end())
		{
			QuickTapThumbJob job;
			job.clipId = item.clipId;
			job.dpi = m_dpi;
			job.thumbH = thumbH;
			job.maxThumbW = maxThumbW;
			m_pendingThumbJobs.push_back(job);
			m_inFlightThumbIds.insert(item.clipId);
			queuedAny = true;
		}
		::LeaveCriticalSection(&m_thumbLock);
	}

	if (queuedAny && m_thumbWakeEvent != NULL)
	{
		::SetEvent(m_thumbWakeEvent);
	}
}

LRESULT CQuickTapPopupWnd::OnThumbReady(WPARAM /*wParam*/, LPARAM /*lParam*/)
{
	std::vector<QuickTapThumbResult> results;
	::EnterCriticalSection(&m_thumbLock);
	results.swap(m_completedThumbs);
	::LeaveCriticalSection(&m_thumbLock);

	if (results.empty())
		return 0;

	bool needRepaint = false;
	int pageStart = m_currentPage * ItemsPerPage();
	int pageEnd = pageStart + CurrentPageItemCount();

	for (size_t i = 0; i < results.size(); ++i)
	{
		const QuickTapThumbResult& r = results[i];
		QuickTapThumbCacheEntry& entry = m_thumbCache[r.clipId];
		if (entry.hThumb != NULL)
		{
			::DeleteObject(entry.hThumb);
			entry.hThumb = NULL;
		}

		entry.dpi = r.dpi;
		entry.imgWidth = r.imgWidth;
		entry.imgHeight = r.imgHeight;
		entry.hThumb = r.hThumb;
		entry.failed = !r.ok;
		entry.lastUsed = ++m_thumbCacheTick;

		for (size_t j = 0; j < m_items.size(); ++j)
		{
			if (m_items[j].clipId == r.clipId && m_items[j].kind == QT_ITEM_IMAGE)
			{
				if (r.ok && r.imgWidth > 0 && r.imgHeight > 0)
				{
					m_items[j].imgWidth = r.imgWidth;
					m_items[j].imgHeight = r.imgHeight;
					m_items[j].displayText.Format(_T("[图片] %d × %d"), r.imgWidth, r.imgHeight);
				}
				if ((int)j >= pageStart && (int)j < pageEnd)
				{
					needRepaint = true;
				}
			}
		}
	}

	EvictThumbCacheIfNeeded();

	if (needRepaint && IsPopupVisible())
	{
		Invalidate(FALSE);
	}
	return 0;
}

int CQuickTapPopupWnd::QueryMonitorDpi(HMONITOR hMon, HWND fallbackWnd)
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

void CQuickTapPopupWnd::EnsureFontsForDpi()
{
	if (m_fontText.GetSafeHandle() != NULL && m_fontDpi == m_dpi)
		return;

	if (m_fontText.GetSafeHandle() != NULL) m_fontText.DeleteObject();
	if (m_fontSmall.GetSafeHandle() != NULL) m_fontSmall.DeleteObject();
	if (m_fontBadge.GetSafeHandle() != NULL) m_fontBadge.DeleteObject();

	LOGFONT lf = {};
	lf.lfHeight = -ScaleDpi(13);
	lf.lfWeight = FW_NORMAL;
	lf.lfCharSet = DEFAULT_CHARSET;
	_tcscpy_s(lf.lfFaceName, _T("Microsoft YaHei UI"));
	m_fontText.CreateFontIndirect(&lf);

	lf.lfHeight = -ScaleDpi(11);
	m_fontSmall.CreateFontIndirect(&lf);

	lf.lfHeight = -ScaleDpi(10);
	lf.lfWeight = FW_SEMIBOLD;
	m_fontBadge.CreateFontIndirect(&lf);

	m_fontDpi = m_dpi;
}

void CQuickTapPopupWnd::UpdateWindowBounds(CPoint anchorPt)
{
	HMONITOR hMon = ::MonitorFromPoint(anchorPt, MONITOR_DEFAULTTONEAREST);
	MONITORINFO mi = {};
	mi.cbSize = sizeof(mi);
	CRect rcWork(0, 0, ::GetSystemMetrics(SM_CXSCREEN), ::GetSystemMetrics(SM_CYSCREEN));
	if (hMon != NULL && ::GetMonitorInfo(hMon, &mi))
	{
		rcWork = mi.rcWork;
	}

	m_dpi = QueryMonitorDpi(hMon, m_hWnd);
	EnsureFontsForDpi();

	int count = max(1, CurrentPageItemCount());
	int width = ScaleDpi(320);
	int padTop = ScaleDpi(6);
	int rowH = ScaleDpi(28);
	int footerH = ScaleDpi(22);
	int height = padTop + count * rowH + footerH + ScaleDpi(4);

	int maxW = max(240, (int)(rcWork.Width() * 0.55));
	int maxH = max(180, (int)(rcWork.Height() * 0.70));
	if (width > maxW) width = maxW;
	if (height > maxH) height = maxH;

	int x = anchorPt.x;
	int y = anchorPt.y + ScaleDpi(6);

	if (x + width > rcWork.right - 4)
		x = rcWork.right - width - 4;
	if (x < rcWork.left + 4)
		x = rcWork.left + 4;

	if (y + height > rcWork.bottom - 4)
		y = anchorPt.y - height - ScaleDpi(22);
	if (y < rcWork.top + 4)
		y = rcWork.top + 4;

	SetWindowPos(&wndTopMost, x, y, width, height, SWP_NOACTIVATE | SWP_SHOWWINDOW);
	Invalidate(FALSE);
}

void CQuickTapPopupWnd::ShowAtCaret(long triggerKey)
{
	if (!::IsWindow(m_hWnd))
		return;

	m_triggerKey = triggerKey;
	m_targetHwnd = ::GetForegroundWindow();
	theApp.m_activeWnd.TrackActiveWnd(true);

	LoadItems();
	if (m_items.empty())
	{
		HidePopup();
		return;
	}

	CPoint pt(-1, -1);
	const bool isRemote = IsRemoteDesktopWindow(m_targetHwnd);
	if (!isRemote)
	{
		pt = theApp.m_activeWnd.FocusCaret();

		// Guard against bogus top-left coordinates reported by self-drawn/Electron/Flutter windows
		if (pt.x != -1 && pt.y != -1)
		{
			bool invalidCaret = (pt.x <= 5 && pt.y <= 5);
			CRect rcTarget;
			if (!invalidCaret && m_targetHwnd != NULL && ::GetWindowRect(m_targetHwnd, &rcTarget))
			{
				if (!rcTarget.PtInRect(pt))
				{
					invalidCaret = true;
				}
				else if ((pt.x - rcTarget.left) <= 12 && (pt.y - rcTarget.top) <= 12)
				{
					invalidCaret = true;
				}
			}
			if (invalidCaret)
			{
				pt.SetPoint(-1, -1);
			}
		}
	}

	if (pt.x == -1 || pt.y == -1 || (pt.x == 0 && pt.y == 0))
	{
		::GetCursorPos(&pt);
		pt.x += 10;
		pt.y += 14;
	}

	HMONITOR hMon = ::MonitorFromPoint(pt, MONITOR_DEFAULTTONEAREST);
	m_dpi = QueryMonitorDpi(hMon, m_hWnd);
	EnsureFontsForDpi();

	EnsureCurrentPageThumbnails();
	UpdateWindowBounds(pt);
	if (m_pHook != NULL)
	{
		m_pHook->SetPopupVisible(true, m_hWnd);
	}
}

void CQuickTapPopupWnd::HidePopup()
{
	CQuickTapImagePreviewWnd::HideShared(m_hWnd);
	m_trackingMouseLeave = false;
	if (m_pHook != NULL)
	{
		m_pHook->SetPopupVisible(false, NULL);
	}
	if (::IsWindow(m_hWnd) && ::IsWindowVisible(m_hWnd))
	{
		ShowWindow(SW_HIDE);
	}
	ClearItems();
}

void CQuickTapPopupWnd::HandleAction(WPARAM action)
{
	if (!IsPopupVisible())
		return;

	int count = CurrentPageItemCount();
	if (count <= 0)
	{
		HidePopup();
		return;
	}

	switch (action)
	{
	case QT_ACT_SELECT_1:
	case QT_ACT_SELECT_2:
	case QT_ACT_SELECT_3:
	case QT_ACT_SELECT_4:
	case QT_ACT_SELECT_5:
	case QT_ACT_SELECT_6:
	case QT_ACT_SELECT_7:
	case QT_ACT_SELECT_8:
	case QT_ACT_SELECT_9:
	{
		int idx = (int)(action - QT_ACT_SELECT_1);
		if (idx >= 0 && idx < count)
		{
			SelectAndPaste(idx);
		}
		else
		{
			HidePopup();
		}
		break;
	}
	case QT_ACT_CONFIRM:
		SelectAndPaste(m_selectedIndex);
		break;
	case QT_ACT_UP:
		if (m_selectedIndex > 0)
		{
			m_selectedIndex--;
		}
		else if (m_currentPage > 0)
		{
			m_currentPage--;
			EnsureCurrentPageThumbnails();
			m_selectedIndex = CurrentPageItemCount() - 1;
		}
		Invalidate(FALSE);
		break;
	case QT_ACT_DOWN:
		if (m_selectedIndex + 1 < count)
		{
			m_selectedIndex++;
		}
		else if (m_currentPage + 1 < PageCount())
		{
			m_currentPage++;
			EnsureCurrentPageThumbnails();
			m_selectedIndex = 0;
		}
		Invalidate(FALSE);
		break;
	case QT_ACT_PREV_PAGE:
		if (m_currentPage > 0)
		{
			CQuickTapImagePreviewWnd::HideShared(m_hWnd);
			m_currentPage--;
			EnsureCurrentPageThumbnails();
			m_selectedIndex = min(m_selectedIndex, max(0, CurrentPageItemCount() - 1));
			Invalidate(FALSE);
		}
		break;
	case QT_ACT_NEXT_PAGE:
		if (m_currentPage + 1 < PageCount())
		{
			CQuickTapImagePreviewWnd::HideShared(m_hWnd);
			m_currentPage++;
			EnsureCurrentPageThumbnails();
			m_selectedIndex = min(m_selectedIndex, max(0, CurrentPageItemCount() - 1));
			Invalidate(FALSE);
		}
		break;
	case QT_ACT_OPEN_SEARCH:
		OpenDittoSearch();
		break;
	case QT_ACT_CANCEL:
	default:
		HidePopup();
		break;
	}
}

void CQuickTapPopupWnd::OpenDittoSearch()
{
	const HWND targetWnd = m_targetHwnd;
	HidePopup();
	SendCleanupKeysIfNeeded(targetWnd);
	if (theApp.m_pMainWnd != NULL && ::IsWindow(theApp.m_pMainWnd->GetSafeHwnd()))
	{
		::PostMessage(theApp.m_pMainWnd->GetSafeHwnd(), WM_OPEN_CLOSE_WINDOW, TRUE, 0);
	}
}

bool CQuickTapPopupWnd::DetectImeComposition(HWND targetWnd)
{
	if (targetWnd == NULL || !::IsWindow(targetWnd))
		return false;

	GUITHREADINFO gti = {};
	gti.cbSize = sizeof(gti);
	DWORD tid = ::GetWindowThreadProcessId(targetWnd, NULL);
	HWND focusWnd = targetWnd;
	if (tid != 0 && ::GetGUIThreadInfo(tid, &gti) && gti.hwndFocus != NULL)
	{
		focusWnd = gti.hwndFocus;
	}

	HWND imeWnd = ::ImmGetDefaultIMEWnd(focusWnd);
	if (imeWnd == NULL)
		return false;

	DWORD_PTR openStatus = 0;
	if (!::SendMessageTimeout(imeWnd, WM_IME_CONTROL, IMC_GETOPENSTATUS, 0,
		SMTO_ABORTIFHUNG, 40, &openStatus) || openStatus == 0)
	{
		return false;
	}

	// Check if there is an active composition window/string via thread attachment
	bool composing = false;
	DWORD curTid = ::GetCurrentThreadId();
	if (tid != 0 && tid != curTid && ::AttachThreadInput(curTid, tid, TRUE))
	{
		HIMC hIMC = ::ImmGetContext(focusWnd);
		if (hIMC != NULL)
		{
			LONG compLen = ::ImmGetCompositionStringW(hIMC, GCS_COMPSTR, NULL, 0);
			if (compLen > 0)
			{
				composing = true;
			}
			::ImmReleaseContext(focusWnd, hIMC);
		}
		::AttachThreadInput(curTid, tid, FALSE);
	}
	return composing;
}

bool CQuickTapPopupWnd::IsRemoteDesktopWindow(HWND targetWnd)
{
	if (targetWnd == NULL || !::IsWindow(targetWnd))
		return false;

	CString proc = GetProcessName(targetWnd);
	proc.MakeLower();
	return proc.Find(_T("rustdesk")) >= 0 ||
		proc.Find(_T("mstsc")) >= 0 ||
		proc.Find(_T("todesk")) >= 0 ||
		proc.Find(_T("sunlogin")) >= 0 ||
		proc.Find(_T("anydesk")) >= 0 ||
		proc.Find(_T("parsec")) >= 0 ||
		proc.Find(_T("teamviewer")) >= 0 ||
		proc.Find(_T("vmware")) >= 0 ||
		proc.Find(_T("vnc")) >= 0;
}

static void SendVirtualKeyTap(WORD vk, DWORD holdMs)
{
	WORD scan = (WORD)::MapVirtualKey(vk, MAPVK_VK_TO_VSC);

	INPUT down = {};
	down.type = INPUT_KEYBOARD;
	down.ki.wVk = vk;
	down.ki.wScan = scan;
	down.ki.dwExtraInfo = QUICKTAP_INJECTED_EXTRA_INFO;
	::SendInput(1, &down, sizeof(INPUT));

	if (holdMs > 0)
	{
		::Sleep(holdMs);
	}

	INPUT up = {};
	up.type = INPUT_KEYBOARD;
	up.ki.wVk = vk;
	up.ki.wScan = scan;
	up.ki.dwFlags = KEYEVENTF_KEYUP;
	up.ki.dwExtraInfo = QUICKTAP_INJECTED_EXTRA_INFO;
	::SendInput(1, &up, sizeof(INPUT));
}

void CQuickTapPopupWnd::SendCleanupKeysIfNeeded(HWND targetWnd)
{
	if (!CQuickTapHook::TriggerKeyNeedsCleanup(m_triggerKey))
		return;

	const bool isRemote = IsRemoteDesktopWindow(targetWnd);

	if (!isRemote && DetectImeComposition(targetWnd))
	{
		SendVirtualKeyTap(VK_ESCAPE, 8);
		::Sleep(25);
	}
	else
	{
		const DWORD holdMs = isRemote ? 15 : 8;
		const DWORD settleMs = isRemote ? 65 : 25;

		// The 2nd trigger tap is swallowed in CQuickTapHook, so only the 1st tap needs cleanup.
		SendVirtualKeyTap(VK_BACK, holdMs);
		::Sleep(settleMs);
	}
}

void CQuickTapPopupWnd::SelectAndPaste(int pageIndex)
{
	int globalIndex = m_currentPage * ItemsPerPage() + pageIndex;
	if (globalIndex < 0 || globalIndex >= (int)m_items.size())
	{
		HidePopup();
		return;
	}

	const int clipId = m_items[globalIndex].clipId;
	const QuickTapItemKind kind = m_items[globalIndex].kind;
	const HWND targetWnd = m_targetHwnd;

	HidePopup();

	SendCleanupKeysIfNeeded(targetWnd);

	CProcessPaste paste;
	paste.GetClipIDs().Add(clipId);
	paste.m_bSendPaste = true;
	paste.m_bActivateTarget = (targetWnd != NULL && ::GetForegroundWindow() != targetWnd);

	CSpecialPasteOptions opts;
	const BOOL pastePlainText = CGetSetOptions::GetQuickTapPastePlainText();
	const long imageFileMode = CGetSetOptions::GetQuickTapImageFilePasteMode();

	switch (kind)
	{
	case QT_ITEM_IMAGE:
		opts.m_pasteAsPlainText = false;
		break;
	case QT_ITEM_IMAGE_FILE:
		opts.m_pasteAsPlainText = (imageFileMode == 1);
		break;
	case QT_ITEM_FILE:
		opts.m_pasteAsPlainText = (pastePlainText != FALSE);
		break;
	case QT_ITEM_TEXT:
	default:
		opts.m_pasteAsPlainText = (pastePlainText != FALSE);
		break;
	}

	paste.m_pasteOptions = opts;
	paste.DoPaste();
}

int CQuickTapPopupWnd::HitTestRow(CPoint pt) const
{
	int padTop = ScaleDpi(6);
	int rowH = ScaleDpi(28);
	int count = CurrentPageItemCount();
	if (pt.y < padTop)
		return -1;
	int row = (pt.y - padTop) / rowH;
	if (row >= 0 && row < count)
		return row;
	return -1;
}

BOOL CQuickTapPopupWnd::OnEraseBkgnd(CDC* /*pDC*/)
{
	return TRUE;
}

int CQuickTapPopupWnd::OnMouseActivate(CWnd* /*pDesktopWnd*/, UINT /*nHitTest*/, UINT /*message*/)
{
	return MA_NOACTIVATE;
}

void CQuickTapPopupWnd::OnMouseMove(UINT /*nFlags*/, CPoint point)
{
	if (!m_trackingMouseLeave)
	{
		TRACKMOUSEEVENT tme = {};
		tme.cbSize = sizeof(tme);
		tme.dwFlags = TME_LEAVE;
		tme.hwndTrack = m_hWnd;
		if (::TrackMouseEvent(&tme))
		{
			m_trackingMouseLeave = true;
		}
	}

	bool overSearch = (!m_rcSearchBtn.IsRectEmpty() && m_rcSearchBtn.PtInRect(point));
	int row = overSearch ? -1 : HitTestRow(point);
	if (row != m_hoverIndex || overSearch != m_hoverSearchBtn)
	{
		m_hoverIndex = row;
		m_hoverSearchBtn = overSearch;
		if (row >= 0)
		{
			m_selectedIndex = row;
		}
		Invalidate(FALSE);
	}

	if (row >= 0)
	{
		int globalIndex = m_currentPage * ItemsPerPage() + row;
		if (globalIndex >= 0 && globalIndex < (int)m_items.size())
		{
			const QuickTapItem& item = m_items[globalIndex];
			if (item.kind == QT_ITEM_IMAGE || item.kind == QT_ITEM_IMAGE_FILE)
			{
				int padTop = ScaleDpi(6);
				int rowH = ScaleDpi(28);
				CRect rcClient;
				GetClientRect(&rcClient);
				CRect rcRow(ScaleDpi(4), padTop + row * rowH, rcClient.right - ScaleDpi(4), padTop + (row + 1) * rowH);
				ClientToScreen(&rcRow);
				CQuickTapImagePreviewWnd::GetShared().RequestPreview(
					m_hWnd, item.clipId, item.imageFilePath, rcRow, m_hWnd);
				return;
			}
		}
	}

	CQuickTapImagePreviewWnd::HideShared(m_hWnd);
}

void CQuickTapPopupWnd::OnMouseLeave()
{
	m_trackingMouseLeave = false;
	if (m_hoverIndex != -1 || m_hoverSearchBtn)
	{
		m_hoverIndex = -1;
		m_hoverSearchBtn = false;
		Invalidate(FALSE);
	}
	CQuickTapImagePreviewWnd::HideShared(m_hWnd);
}

void CQuickTapPopupWnd::OnLButtonDown(UINT /*nFlags*/, CPoint point)
{
	if (!m_rcSearchBtn.IsRectEmpty() && m_rcSearchBtn.PtInRect(point))
	{
		OpenDittoSearch();
		return;
	}
	int row = HitTestRow(point);
	if (row >= 0)
	{
		SelectAndPaste(row);
	}
}

BOOL CQuickTapPopupWnd::OnMouseWheel(UINT /*nFlags*/, short zDelta, CPoint /*pt*/)
{
	if (zDelta > 0)
	{
		HandleAction(QT_ACT_PREV_PAGE);
	}
	else if (zDelta < 0)
	{
		HandleAction(QT_ACT_NEXT_PAGE);
	}
	return TRUE;
}

void CQuickTapPopupWnd::OnDestroy()
{
	CQuickTapImagePreviewWnd::HideShared(m_hWnd);
	StopThumbThread();
	ClearItems();
	ClearThumbCache();
	CWnd::OnDestroy();
}

void CQuickTapPopupWnd::OnPaint()
{
	CPaintDC dc(this);
	CRect rc;
	GetClientRect(&rc);

	CDC memDC;
	memDC.CreateCompatibleDC(&dc);
	CBitmap bmp;
	bmp.CreateCompatibleBitmap(&dc, rc.Width(), rc.Height());
	CBitmap* pOldBmp = memDC.SelectObject(&bmp);

	// Light clean card background + subtle border
	memDC.FillSolidRect(&rc, RGB(250, 250, 252));
	CBrush borderBrush(RGB(205, 210, 220));
	memDC.FrameRect(&rc, &borderBrush);

	memDC.SetBkMode(TRANSPARENT);

	int padX = ScaleDpi(8);
	int padTop = ScaleDpi(6);
	int rowH = ScaleDpi(28);
	int count = CurrentPageItemCount();
	int start = m_currentPage * ItemsPerPage();

	for (int i = 0; i < count; ++i)
	{
		const QuickTapItem& item = m_items[start + i];
		CRect rcRow(ScaleDpi(4), padTop + i * rowH, rc.right - ScaleDpi(4), padTop + (i + 1) * rowH);

		bool isSelected = (i == m_selectedIndex);
		if (isSelected)
		{
			memDC.FillSolidRect(&rcRow, RGB(225, 238, 255));
		}

		// Blue vertical indicator bar for previously pasted items (matching Ditto main window)
		if (item.wasPasted)
		{
			CRect rcPasted(rcRow.left + 1, rcRow.top + ScaleDpi(3),
				rcRow.left + 1 + ScaleDpi(3), rcRow.bottom - ScaleDpi(3));
			memDC.FillSolidRect(&rcPasted, CGetSetOptions::m_Theme.ClipPastedColor());
		}

		// Index number (1..9)
		CRect rcNum(rcRow.left + ScaleDpi(8), rcRow.top, rcRow.left + ScaleDpi(24), rcRow.bottom);
		CFont* pOldFont = memDC.SelectObject(&m_fontText);
		memDC.SetTextColor(isSelected ? RGB(20, 95, 200) : RGB(110, 118, 130));
		CString numStr;
		numStr.Format(_T("%d."), i + 1);
		memDC.DrawText(numStr, &rcNum, DT_LEFT | DT_VCENTER | DT_SINGLELINE);

		// Type badge (文 / 图 / 件)
		COLORREF badgeBg = RGB(230, 234, 240);
		COLORREF badgeFg = RGB(70, 80, 95);
		if (item.kind == QT_ITEM_IMAGE || item.kind == QT_ITEM_IMAGE_FILE)
		{
			badgeBg = RGB(220, 244, 228);
			badgeFg = RGB(26, 128, 66);
		}
		else if (item.kind == QT_ITEM_FILE)
		{
			badgeBg = RGB(252, 238, 215);
			badgeFg = RGB(168, 98, 12);
		}

		int badgeSize = ScaleDpi(18);
		int badgeY = rcRow.top + (rowH - badgeSize) / 2;
		CRect rcBadge(rcNum.right + ScaleDpi(2), badgeY, rcNum.right + ScaleDpi(2) + badgeSize, badgeY + badgeSize);
		memDC.FillSolidRect(&rcBadge, badgeBg);
		memDC.SelectObject(&m_fontBadge);
		memDC.SetTextColor(badgeFg);
		memDC.DrawText(item.badgeText, &rcBadge, DT_CENTER | DT_VCENTER | DT_SINGLELINE);

		int textLeft = rcBadge.right + ScaleDpi(6);

		// Optional small thumbnail for clipboard images (served from persistent LRU cache)
		HBITMAP hThumb = (item.kind == QT_ITEM_IMAGE) ? FindCachedThumbnail(item.clipId) : NULL;
		if (hThumb != NULL)
		{
			BITMAP bm = {};
			if (::GetObject(hThumb, sizeof(bm), &bm) > 0)
			{
				CDC thumbDC;
				thumbDC.CreateCompatibleDC(&memDC);
				HGDIOBJ oldThumb = thumbDC.SelectObject(hThumb);
				int thumbY = rcRow.top + (rowH - bm.bmHeight) / 2;
				memDC.BitBlt(textLeft, thumbY, bm.bmWidth, bm.bmHeight, &thumbDC, 0, 0, SRCCOPY);
				thumbDC.SelectObject(oldThumb);
				textLeft += bm.bmWidth + ScaleDpi(6);
			}
		}

		// Main text snippet
		CRect rcText(textLeft, rcRow.top, rcRow.right - padX, rcRow.bottom);
		memDC.SelectObject(&m_fontText);
		memDC.SetTextColor(isSelected ? RGB(15, 30, 55) : RGB(38, 42, 50));
		memDC.DrawText(item.displayText, &rcText, DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_END_ELLIPSIS | DT_NOPREFIX);

		memDC.SelectObject(pOldFont);
	}

	// Footer hint bar + clickable "Search (Tab)" button
	int footerTop = rc.bottom - ScaleDpi(22);
	memDC.FillSolidRect(1, footerTop, rc.Width() - 2, 1, RGB(230, 234, 240));

	int searchBtnW = ScaleDpi(76);
	m_rcSearchBtn = CRect(rc.right - searchBtnW - ScaleDpi(6), footerTop + ScaleDpi(3),
		rc.right - ScaleDpi(6), rc.bottom - ScaleDpi(3));

	CRect rcFooter(ScaleDpi(10), footerTop + 2, m_rcSearchBtn.left - ScaleDpi(4), rc.bottom - 2);
	CFont* pOldFont = memDC.SelectObject(&m_fontSmall);
	memDC.SetTextColor(RGB(130, 138, 150));
	CString footer;
	footer.Format(_T("%d/%d页 1-%d/空格 -/=翻页"), m_currentPage + 1, PageCount(), ItemsPerPage());
	memDC.DrawText(footer, &rcFooter, DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_END_ELLIPSIS);

	// Draw clickable search pill button
	memDC.FillSolidRect(&m_rcSearchBtn, m_hoverSearchBtn ? RGB(210, 229, 255) : RGB(236, 241, 248));
	memDC.SetTextColor(m_hoverSearchBtn ? RGB(15, 80, 185) : RGB(55, 95, 165));
	memDC.DrawText(_T("搜索 (Tab)"), &m_rcSearchBtn, DT_CENTER | DT_VCENTER | DT_SINGLELINE);
	memDC.SelectObject(pOldFont);

	dc.BitBlt(0, 0, rc.Width(), rc.Height(), &memDC, 0, 0, SRCCOPY);
	memDC.SelectObject(pOldBmp);
}
