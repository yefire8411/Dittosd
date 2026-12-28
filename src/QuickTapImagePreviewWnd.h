#pragma once

#include <unordered_map>
#include <vector>

#define WM_QUICKTAP_PREVIEW_READY (WM_APP + 214)

struct QuickTapPreviewCacheEntry
{
	int imgWidth;
	int imgHeight;
	int dpi;
	HBITMAP hPreview;
	CString caption;
	ULONGLONG lastUsed;
	bool hasImage;

	QuickTapPreviewCacheEntry()
		: imgWidth(0)
		, imgHeight(0)
		, dpi(96)
		, hPreview(NULL)
		, lastUsed(0)
		, hasImage(false)
	{
	}
};

struct QuickTapPreviewJob
{
	ULONGLONG seq;
	int clipId;
	int dpi;
	int maxImgW;
	int maxImgH;
	CString imageFilePath;

	QuickTapPreviewJob()
		: seq(0)
		, clipId(0)
		, dpi(96)
		, maxImgW(420)
		, maxImgH(300)
	{
	}
};

struct QuickTapPreviewResult
{
	ULONGLONG seq;
	int clipId;
	int dpi;
	int imgWidth;
	int imgHeight;
	HBITMAP hPreview;
	CString caption;
	bool hasImage;

	QuickTapPreviewResult()
		: seq(0)
		, clipId(0)
		, dpi(96)
		, imgWidth(0)
		, imgHeight(0)
		, hPreview(NULL)
		, hasImage(false)
	{
	}
};

class CQuickTapImagePreviewWnd : public CWnd
{
public:
	static CQuickTapImagePreviewWnd& GetShared();
	static void HideShared(HWND ownerWnd = NULL);
	static void InvalidateSharedClipCache(int clipId);
	static void ShutdownShared();

	CQuickTapImagePreviewWnd();
	virtual ~CQuickTapImagePreviewWnd();

	void RequestPreview(HWND ownerWnd, int clipId, const CString& imageFilePath,
		const CRect& rowScreenRect, HWND anchorWnd = NULL);
	void HidePreview(HWND ownerWnd = NULL);
	void InvalidateClipCache(int clipId);

protected:
	afx_msg void OnPaint();
	afx_msg BOOL OnEraseBkgnd(CDC* pDC);
	afx_msg int OnMouseActivate(CWnd* pDesktopWnd, UINT nHitTest, UINT message);
	afx_msg void OnTimer(UINT_PTR nIDEvent);
	afx_msg void OnDestroy();
	afx_msg LRESULT OnPreviewReady(WPARAM wParam, LPARAM lParam);
	DECLARE_MESSAGE_MAP()

private:
	bool EnsureCreated();
	void StartWorkerIfNeeded();
	void StopWorker();
	void ClearCache();
	void EvictCacheIfNeeded();
	void EnsureFontForDpi();
	void ShowEntry(const QuickTapPreviewCacheEntry& entry);
	void HideWindowOnly();
	bool IsOwnerStillHovered() const;
	int ScaleDpi(int val) const;
	void ComputeMaxPreviewBox(const CRect& anchorRect, int& outMaxW, int& outMaxH) const;

	static unsigned __stdcall WorkerEntry(void* pParam);
	void WorkerLoop();
	static QuickTapPreviewResult LoadPreviewBlocking(const QuickTapPreviewJob& job);
	static bool IsSupportedImageFile(const CString& path);
	static bool ExtractFirstHDropPath(const void* pData, int dataLen, CString& outPath);
	static int QueryMonitorDpi(HMONITOR hMon, HWND fallbackWnd);

	static const UINT_PTR TIMER_HOVER_DELAY = 1;
	static const UINT HOVER_DELAY_MS = 140;
	static const size_t MAX_IMAGE_CACHE = 10;
	static const size_t MAX_NEGATIVE_CACHE = 200;

	static CQuickTapImagePreviewWnd* s_shared;

	HWND m_ownerWnd;
	HWND m_anchorWnd;
	int m_pendingClipId;
	CString m_pendingImageFilePath;
	CRect m_rowScreenRect;
	ULONGLONG m_requestSeq;

	// Currently displayed preview info (HBITMAP is owned by m_cache)
	int m_shownClipId;
	int m_dpi;
	int m_fontDpi;
	CFont m_fontCaption;

	std::unordered_map<int, QuickTapPreviewCacheEntry> m_cache;
	ULONGLONG m_cacheTick;

	CRITICAL_SECTION m_workerLock;
	HANDLE m_wakeEvent;
	HANDLE m_workerThread;
	volatile bool m_stopWorker;
	bool m_hasPendingJob;
	QuickTapPreviewJob m_latestJob;
	std::vector<QuickTapPreviewResult> m_completedResults;
};
