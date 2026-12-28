#pragma once

#include <vector>
#include <deque>
#include <unordered_map>
#include <unordered_set>
#include <memory>
#include "QuickTapHook.h"

#define WM_QUICKTAP_THUMB_READY (WM_APP + 213)

enum QuickTapItemKind
{
	QT_ITEM_TEXT = 0,
	QT_ITEM_IMAGE = 1,
	QT_ITEM_IMAGE_FILE = 2,
	QT_ITEM_FILE = 3
};

struct QuickTapItem
{
	int clipId;
	QuickTapItemKind kind;
	CString displayText;
	CString badgeText;
	CString imageFilePath;
	int imgWidth;
	int imgHeight;
	bool wasPasted;

	QuickTapItem()
		: clipId(0)
		, kind(QT_ITEM_TEXT)
		, imgWidth(0)
		, imgHeight(0)
		, wasPasted(false)
	{
	}
};

struct QuickTapThumbCacheEntry
{
	int imgWidth;
	int imgHeight;
	int dpi;
	HBITMAP hThumb;
	ULONGLONG lastUsed;
	bool failed;

	QuickTapThumbCacheEntry()
		: imgWidth(0)
		, imgHeight(0)
		, dpi(96)
		, hThumb(NULL)
		, lastUsed(0)
		, failed(false)
	{
	}
};

struct QuickTapThumbJob
{
	int clipId;
	int dpi;
	int thumbH;
	int maxThumbW;
};

struct QuickTapThumbResult
{
	int clipId;
	int dpi;
	int imgWidth;
	int imgHeight;
	HBITMAP hThumb;
	bool ok;
};

class CQuickTapPopupWnd : public CWnd
{
public:
	CQuickTapPopupWnd();
	virtual ~CQuickTapPopupWnd();

	bool CreatePopup(CWnd* pParent);
	void SetHook(CQuickTapHook* pHook) { m_pHook = pHook; }
	void ShowAtCaret(long triggerKey);
	void HidePopup();
	bool IsPopupVisible() const;

	void HandleAction(WPARAM action);
	void OpenDittoSearch();

protected:
	afx_msg void OnPaint();
	afx_msg BOOL OnEraseBkgnd(CDC* pDC);
	afx_msg int OnMouseActivate(CWnd* pDesktopWnd, UINT nHitTest, UINT message);
	afx_msg void OnMouseMove(UINT nFlags, CPoint point);
	afx_msg void OnMouseLeave();
	afx_msg void OnLButtonDown(UINT nFlags, CPoint point);
	afx_msg BOOL OnMouseWheel(UINT nFlags, short zDelta, CPoint pt);
	afx_msg void OnDestroy();
	afx_msg LRESULT OnThumbReady(WPARAM wParam, LPARAM lParam);
	DECLARE_MESSAGE_MAP()

private:
	void ClearItems();
	void ClearThumbCache();
	void EvictThumbCacheIfNeeded();
	HBITMAP FindCachedThumbnail(int clipId) const;
	void StartThumbThreadIfNeeded();
	void StopThumbThread();
	static unsigned __stdcall ThumbWorkerEntry(void* pParam);
	void ThumbWorkerLoop();
	static QuickTapThumbResult LoadThumbnailBlocking(const QuickTapThumbJob& job);

	void LoadItems();
	void EnsureCurrentPageThumbnails();
	void SelectAndPaste(int pageIndex);
	void SendCleanupKeysIfNeeded(HWND targetWnd);
	void UpdateWindowBounds(CPoint anchorPt);
	int HitTestRow(CPoint pt) const;
	int ItemsPerPage() const;
	int PageCount() const;
	int CurrentPageItemCount() const;
	int ScaleDpi(int val) const;

	static bool IsImageFileExtension(const CString& path);
	static bool ParseHDropPaths(const void* pData, int dataLen, std::vector<CString>& outPaths);
	static CString CompressDisplayText(const CString& text);
	static bool DetectImeComposition(HWND targetWnd);
	static bool IsRemoteDesktopWindow(HWND targetWnd);
	static int QueryMonitorDpi(HMONITOR hMon, HWND fallbackWnd);
	void EnsureFontsForDpi();

	static const int MAX_PAGES = 5;
	static const size_t MAX_THUMB_CACHE = 80;

	std::vector<QuickTapItem> m_items;
	std::unordered_map<int, QuickTapThumbCacheEntry> m_thumbCache;
	ULONGLONG m_thumbCacheTick;

	CRITICAL_SECTION m_thumbLock;
	HANDLE m_thumbWakeEvent;
	HANDLE m_thumbThread;
	volatile bool m_stopThumbThread;
	std::deque<QuickTapThumbJob> m_pendingThumbJobs;
	std::unordered_set<int> m_inFlightThumbIds;
	std::vector<QuickTapThumbResult> m_completedThumbs;
	int m_itemsPerPage;
	int m_currentPage;
	int m_selectedIndex; // 0 .. CurrentPageItemCount()-1
	int m_hoverIndex;
	bool m_hoverSearchBtn;
	bool m_trackingMouseLeave;
	CRect m_rcSearchBtn;
	long m_triggerKey;
	HWND m_targetHwnd;
	CQuickTapHook* m_pHook;
	int m_dpi;
	int m_fontDpi;
	CFont m_fontText;
	CFont m_fontSmall;
	CFont m_fontBadge;
};
