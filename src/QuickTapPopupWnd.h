#pragma once

#include <vector>
#include <memory>
#include "QuickTapHook.h"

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
	int imgWidth;
	int imgHeight;
	HBITMAP hThumb;
	bool wasPasted;

	QuickTapItem()
		: clipId(0)
		, kind(QT_ITEM_TEXT)
		, imgWidth(0)
		, imgHeight(0)
		, hThumb(NULL)
		, wasPasted(false)
	{
	}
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
	afx_msg void OnLButtonDown(UINT nFlags, CPoint point);
	afx_msg BOOL OnMouseWheel(UINT nFlags, short zDelta, CPoint pt);
	afx_msg void OnDestroy();
	DECLARE_MESSAGE_MAP()

private:
	void ClearItems();
	void LoadItems();
	void LoadThumbnailForItem(QuickTapItem& item);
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

	std::vector<QuickTapItem> m_items;
	int m_itemsPerPage;
	int m_currentPage;
	int m_selectedIndex; // 0 .. CurrentPageItemCount()-1
	int m_hoverIndex;
	bool m_hoverSearchBtn;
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
