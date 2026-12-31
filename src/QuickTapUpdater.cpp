#include "stdafx.h"
#include "CP_Main.h"
#include "MainFrm.h"
#include "QuickTapUpdater.h"
#include "QuickTapHook.h"
#include <winhttp.h>
#include <shellapi.h>
#include <sddl.h>
#include <string>
#include <vector>

#pragma comment(lib, "winhttp.lib")
#pragma comment(lib, "version.lib")

#define WM_ABOUT_UPDATE_STATUS (WM_APP + 230)

static volatile LONG s_updateCheckInProgress = 0;

struct AboutUiPayload
{
	CString statusText;
	int progressPercent; // -1 = hide bar, -2 = indeterminate, 0..100 = bar
	bool busy;
	bool isError;
	bool isSuccess;
};

enum OptionsNavPage
{
	OPT_PAGE_GENERAL = 0,
	OPT_PAGE_QUICKTAP = 1,
	OPT_PAGE_ABOUT = 2
};

enum OptionsHitId
{
	HIT_NONE = 0,
	HIT_NAV_GENERAL,
	HIT_NAV_QUICKTAP,
	HIT_NAV_ABOUT,
	// General page
	HIT_ADMIN_BTN,
	HIT_ADMIN_AUTO_TOGGLE,
	// QuickTap page
	HIT_QT_ENABLE_TOGGLE,
	HIT_QT_KEY_BACKTICK,
	HIT_QT_KEY_SEMICOLON,
	HIT_QT_KEY_CAPSLOCK,
	HIT_QT_KEY_COMMA,
	HIT_QT_KEY_V,
	HIT_QT_ROWS_5,
	HIT_QT_ROWS_6,
	HIT_QT_ROWS_7,
	HIT_QT_ROWS_8,
	HIT_QT_ROWS_9,
	HIT_QT_TEXT_IMG_TOGGLE,
	HIT_QT_PLAIN_TEXT_TOGGLE,
	HIT_QT_IMGFILE_IMAGE,
	HIT_QT_IMGFILE_PATH,
	// About page
	HIT_GITHUB_BTN,
	HIT_CHECK_BTN,
	HIT_AUTO_UPDATE_TOGGLE
};

struct HitZone
{
	int id;
	CRect rect;
	bool disabled;
};

class CQuickTapAboutWnd : public CWnd
{
public:
	CQuickTapAboutWnd()
		: m_mainHwnd(NULL)
		, m_dpi(96)
		, m_activePage(OPT_PAGE_GENERAL)
		, m_hoverId(HIT_NONE)
		, m_trackingMouseLeave(false)
		, m_busy(false)
		, m_progressPercent(-1)
		, m_isError(false)
		, m_isSuccess(false)
		, m_hAppIcon(NULL)
		, m_hSmallIcon(NULL)
	{
	}

	virtual ~CQuickTapAboutWnd()
	{
		if (m_hAppIcon != NULL)
		{
			::DestroyIcon(m_hAppIcon);
			m_hAppIcon = NULL;
		}
		if (m_hSmallIcon != NULL)
		{
			::DestroyIcon(m_hSmallIcon);
			m_hSmallIcon = NULL;
		}
	}

	bool CreateAndShow(HWND mainHwnd, const CString& verText);
	void PostStatus(const CString& text, int progressPercent, bool busy, bool isError = false, bool isSuccess = false);

protected:
	afx_msg void OnPaint();
	afx_msg BOOL OnEraseBkgnd(CDC* pDC);
	afx_msg void OnMouseMove(UINT nFlags, CPoint point);
	afx_msg void OnMouseLeave();
	afx_msg void OnLButtonDown(UINT nFlags, CPoint point);
	afx_msg void OnKeyDown(UINT nChar, UINT nRepCnt, UINT nFlags);
	afx_msg LRESULT OnUpdateStatusMsg(WPARAM wParam, LPARAM lParam);
	afx_msg void OnDestroy();
	DECLARE_MESSAGE_MAP()

private:
	int S(int v) const { return ::MulDiv(v, m_dpi, 96); }
	static void AddRoundedRectPath(Gdiplus::GraphicsPath& path, float x, float y, float w, float h, float r);
	void EnsureFonts();
	int HitTestControl(CPoint pt) const;
	void SendMainQuickTapCmd(UINT cmdId);
	void DrawNavIcon(Gdiplus::Graphics& g, int page, const CRect& rcIcon, bool active);

	HWND m_mainHwnd;
	int m_dpi;
	int m_activePage;
	int m_hoverId;
	bool m_trackingMouseLeave;
	CString m_verText;
	CString m_statusText;
	std::vector<HitZone> m_hitZones;
	bool m_busy;
	int m_progressPercent;
	bool m_isError;
	bool m_isSuccess;
	HICON m_hAppIcon;
	HICON m_hSmallIcon;
	CFont m_fontPageTitle;
	CFont m_fontNavHeader;
	CFont m_fontNav;
	CFont m_fontNavActive;
	CFont m_fontTitle;
	CFont m_fontSub;
	CFont m_fontBody;
	CFont m_fontSmall;
	CFont m_fontBtn;
};

static CQuickTapAboutWnd* s_pAboutWnd = NULL;

BEGIN_MESSAGE_MAP(CQuickTapAboutWnd, CWnd)
	ON_WM_PAINT()
	ON_WM_ERASEBKGND()
	ON_WM_MOUSEMOVE()
	ON_WM_MOUSELEAVE()
	ON_WM_LBUTTONDOWN()
	ON_WM_KEYDOWN()
	ON_MESSAGE(WM_ABOUT_UPDATE_STATUS, OnUpdateStatusMsg)
	ON_WM_DESTROY()
END_MESSAGE_MAP()

static const TCHAR* ABOUT_WND_CLASS = _T("DittosdModernAboutWnd");

static int QueryPointDpi(CPoint pt)
{
	HMONITOR hMon = ::MonitorFromPoint(pt, MONITOR_DEFAULTTONEAREST);
	if (hMon != NULL)
	{
		HMODULE hShcore = ::GetModuleHandle(_T("Shcore.dll"));
		if (hShcore == NULL) hShcore = ::LoadLibrary(_T("Shcore.dll"));
		if (hShcore != NULL)
		{
			typedef HRESULT(WINAPI* GetDpiForMonitorFn)(HMONITOR, int, UINT*, UINT*);
			GetDpiForMonitorFn fn = (GetDpiForMonitorFn)::GetProcAddress(hShcore, "GetDpiForMonitor");
			if (fn != NULL)
			{
				UINT x = 0, y = 0;
				if (SUCCEEDED(fn(hMon, 0, &x, &y)) && x >= 72 && x <= 480)
					return (int)x;
			}
		}
	}
	HDC hdc = ::GetDC(NULL);
	int dpi = hdc ? ::GetDeviceCaps(hdc, LOGPIXELSX) : 96;
	if (hdc) ::ReleaseDC(NULL, hdc);
	return (dpi >= 72 && dpi <= 480) ? dpi : 96;
}

void CQuickTapAboutWnd::AddRoundedRectPath(Gdiplus::GraphicsPath& path, float x, float y, float w, float h, float r)
{
	float d = r * 2.0f;
	if (d > w) d = w;
	if (d > h) d = h;
	path.AddArc(x, y, d, d, 180.0f, 90.0f);
	path.AddArc(x + w - d, y, d, d, 270.0f, 90.0f);
	path.AddArc(x + w - d, y + h - d, d, d, 0.0f, 90.0f);
	path.AddArc(x, y + h - d, d, d, 90.0f, 90.0f);
	path.CloseFigure();
}

void CQuickTapAboutWnd::EnsureFonts()
{
	if (m_fontTitle.GetSafeHandle() != NULL)
		return;

	LOGFONT lf = {};
	lf.lfCharSet = DEFAULT_CHARSET;
	_tcscpy_s(lf.lfFaceName, _T("Microsoft YaHei UI"));

	lf.lfHeight = -S(20);
	lf.lfWeight = FW_SEMIBOLD;
	m_fontPageTitle.CreateFontIndirect(&lf);

	lf.lfHeight = -S(13);
	lf.lfWeight = FW_SEMIBOLD;
	m_fontNavHeader.CreateFontIndirect(&lf);

	lf.lfHeight = -S(13);
	lf.lfWeight = FW_NORMAL;
	m_fontNav.CreateFontIndirect(&lf);

	lf.lfHeight = -S(13);
	lf.lfWeight = FW_SEMIBOLD;
	m_fontNavActive.CreateFontIndirect(&lf);

	lf.lfHeight = -S(17);
	lf.lfWeight = FW_SEMIBOLD;
	m_fontTitle.CreateFontIndirect(&lf);

	lf.lfHeight = -S(13);
	lf.lfWeight = FW_NORMAL;
	m_fontSub.CreateFontIndirect(&lf);

	lf.lfHeight = -S(12);
	lf.lfWeight = FW_NORMAL;
	m_fontBody.CreateFontIndirect(&lf);

	lf.lfHeight = -S(11);
	lf.lfWeight = FW_NORMAL;
	m_fontSmall.CreateFontIndirect(&lf);

	lf.lfHeight = -S(12);
	lf.lfWeight = FW_MEDIUM;
	m_fontBtn.CreateFontIndirect(&lf);
}

bool CQuickTapAboutWnd::CreateAndShow(HWND mainHwnd, const CString& verText)
{
	m_mainHwnd = mainHwnd;
	m_verText = verText;
	m_statusText = _T("点击「检查更新」检测 GitHub 最新版本");

	WNDCLASS wc = {};
	if (!::GetClassInfo(AfxGetInstanceHandle(), ABOUT_WND_CLASS, &wc))
	{
		wc.style = CS_HREDRAW | CS_VREDRAW;
		wc.lpfnWndProc = ::DefWindowProc;
		wc.hInstance = AfxGetInstanceHandle();
		wc.hCursor = ::LoadCursor(NULL, IDC_ARROW);
		wc.hIcon = ::LoadIcon(AfxGetInstanceHandle(), MAKEINTRESOURCE(IDR_MAINFRAME));
		wc.hbrBackground = NULL;
		wc.lpszClassName = ABOUT_WND_CLASS;
		if (!::RegisterClass(&wc))
			return false;
	}

	CPoint ptCursor;
	::GetCursorPos(&ptCursor);
	m_dpi = QueryPointDpi(ptCursor);
	EnsureFonts();

	m_hAppIcon = (HICON)::LoadImage(AfxGetInstanceHandle(), MAKEINTRESOURCE(IDR_MAINFRAME),
		IMAGE_ICON, S(44), S(44), LR_DEFAULTCOLOR);
	m_hSmallIcon = (HICON)::LoadImage(AfxGetInstanceHandle(), MAKEINTRESOURCE(IDR_MAINFRAME),
		IMAGE_ICON, S(20), S(20), LR_DEFAULTCOLOR);

	HMONITOR hMon = ::MonitorFromPoint(ptCursor, MONITOR_DEFAULTTONEAREST);
	MONITORINFO mi = {};
	mi.cbSize = sizeof(mi);
	CRect rcWork(0, 0, ::GetSystemMetrics(SM_CXSCREEN), ::GetSystemMetrics(SM_CYSCREEN));
	if (hMon != NULL && ::GetMonitorInfo(hMon, &mi))
	{
		rcWork = mi.rcWork;
	}

	CRect rcClient(0, 0, S(640), S(460));
	DWORD style = WS_OVERLAPPED | WS_CAPTION | WS_SYSMENU | WS_CLIPCHILDREN;
	::AdjustWindowRectEx(&rcClient, style, FALSE, 0);

	int winW = rcClient.Width();
	int winH = rcClient.Height();
	int x = rcWork.left + (rcWork.Width() - winW) / 2;
	int y = rcWork.top + (rcWork.Height() - winH) / 2;

	BOOL ok = CreateEx(0, ABOUT_WND_CLASS, _T("Dittosd 选项"), style, x, y, winW, winH, NULL, NULL);
	if (!ok)
		return false;

	SetWindowPos(&wndTop, x, y, winW, winH, SWP_SHOWWINDOW);
	SetForegroundWindow();
	return true;
}

void CQuickTapAboutWnd::PostStatus(const CString& text, int progressPercent, bool busy, bool isError, bool isSuccess)
{
	if (!::IsWindow(m_hWnd))
		return;
	AboutUiPayload* p = new AboutUiPayload();
	p->statusText = text;
	p->progressPercent = progressPercent;
	p->busy = busy;
	p->isError = isError;
	p->isSuccess = isSuccess;
	if (!::PostMessage(m_hWnd, WM_ABOUT_UPDATE_STATUS, 0, (LPARAM)p))
	{
		delete p;
	}
}

LRESULT CQuickTapAboutWnd::OnUpdateStatusMsg(WPARAM /*wParam*/, LPARAM lParam)
{
	AboutUiPayload* p = reinterpret_cast<AboutUiPayload*>(lParam);
	if (p != NULL)
	{
		m_statusText = p->statusText;
		m_progressPercent = p->progressPercent;
		m_busy = p->busy;
		m_isError = p->isError;
		m_isSuccess = p->isSuccess;
		delete p;
		Invalidate(FALSE);
	}
	return 0;
}

BOOL CQuickTapAboutWnd::OnEraseBkgnd(CDC* /*pDC*/)
{
	return TRUE;
}

int CQuickTapAboutWnd::HitTestControl(CPoint pt) const
{
	for (size_t i = 0; i < m_hitZones.size(); ++i)
	{
		if (!m_hitZones[i].disabled && m_hitZones[i].rect.PtInRect(pt))
		{
			return m_hitZones[i].id;
		}
	}
	return HIT_NONE;
}

void CQuickTapAboutWnd::SendMainQuickTapCmd(UINT cmdId)
{
	if (m_mainHwnd != NULL && ::IsWindow(m_mainHwnd))
	{
		::SendMessage(m_mainHwnd, WM_COMMAND, MAKEWPARAM(cmdId, 0), 0);
	}
	Invalidate(FALSE);
}

void CQuickTapAboutWnd::OnMouseMove(UINT /*nFlags*/, CPoint point)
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

	int hit = HitTestControl(point);
	if (hit != HIT_NONE)
	{
		::SetCursor(::LoadCursor(NULL, IDC_HAND));
	}
	if (hit != m_hoverId)
	{
		m_hoverId = hit;
		Invalidate(FALSE);
	}
}

void CQuickTapAboutWnd::OnMouseLeave()
{
	m_trackingMouseLeave = false;
	if (m_hoverId != HIT_NONE)
	{
		m_hoverId = HIT_NONE;
		Invalidate(FALSE);
	}
}

void CQuickTapAboutWnd::OnLButtonDown(UINT /*nFlags*/, CPoint point)
{
	int hit = HitTestControl(point);
	switch (hit)
	{
	case HIT_NAV_GENERAL:
		m_activePage = OPT_PAGE_GENERAL;
		m_hoverId = HIT_NONE;
		Invalidate(FALSE);
		break;
	case HIT_NAV_QUICKTAP:
		m_activePage = OPT_PAGE_QUICKTAP;
		m_hoverId = HIT_NONE;
		Invalidate(FALSE);
		break;
	case HIT_NAV_ABOUT:
		m_activePage = OPT_PAGE_ABOUT;
		m_hoverId = HIT_NONE;
		Invalidate(FALSE);
		break;
	case HIT_ADMIN_BTN:
		if (!CQuickTapUpdater::IsRunningAsAdmin() && CQuickTapUpdater::RestartAsAdmin(m_mainHwnd))
		{
			DestroyWindow();
		}
		break;
	case HIT_ADMIN_AUTO_TOGGLE:
		CQuickTapUpdater::SetAdminAutoStart(!CGetSetOptions::GetQuickTapAdminAutoStart());
		Invalidate(FALSE);
		break;
	case HIT_QT_ENABLE_TOGGLE:
		SendMainQuickTapCmd(ID_QUICKTAP_ENABLE);
		break;
	case HIT_QT_KEY_BACKTICK:
		SendMainQuickTapCmd(ID_QUICKTAP_KEY_BACKTICK);
		break;
	case HIT_QT_KEY_SEMICOLON:
		SendMainQuickTapCmd(ID_QUICKTAP_KEY_SEMICOLON);
		break;
	case HIT_QT_KEY_CAPSLOCK:
		SendMainQuickTapCmd(ID_QUICKTAP_KEY_CAPSLOCK);
		break;
	case HIT_QT_KEY_COMMA:
		SendMainQuickTapCmd(ID_QUICKTAP_KEY_COMMA);
		break;
	case HIT_QT_KEY_V:
		SendMainQuickTapCmd(ID_QUICKTAP_KEY_V);
		break;
	case HIT_QT_ROWS_5:
		SendMainQuickTapCmd(ID_QUICKTAP_ROWS_5);
		break;
	case HIT_QT_ROWS_6:
		SendMainQuickTapCmd(ID_QUICKTAP_ROWS_6);
		break;
	case HIT_QT_ROWS_7:
		SendMainQuickTapCmd(ID_QUICKTAP_ROWS_7);
		break;
	case HIT_QT_ROWS_8:
		SendMainQuickTapCmd(ID_QUICKTAP_ROWS_8);
		break;
	case HIT_QT_ROWS_9:
		SendMainQuickTapCmd(ID_QUICKTAP_ROWS_9);
		break;
	case HIT_QT_TEXT_IMG_TOGGLE:
		SendMainQuickTapCmd(ID_QUICKTAP_TEXT_IMAGE_ONLY);
		break;
	case HIT_QT_PLAIN_TEXT_TOGGLE:
		SendMainQuickTapCmd(ID_QUICKTAP_PLAIN_TEXT);
		break;
	case HIT_QT_IMGFILE_IMAGE:
		SendMainQuickTapCmd(ID_QUICKTAP_IMGFILE_AS_IMAGE);
		break;
	case HIT_QT_IMGFILE_PATH:
		SendMainQuickTapCmd(ID_QUICKTAP_IMGFILE_AS_PATH);
		break;
	case HIT_GITHUB_BTN:
		::ShellExecute(NULL, _T("open"), _T("https://github.com/yefire8411/Dittosd"), NULL, NULL, SW_SHOWNORMAL);
		break;
	case HIT_CHECK_BTN:
		if (!m_busy)
		{
			CQuickTapUpdater::CheckForUpdatesAsync(m_mainHwnd);
		}
		break;
	case HIT_AUTO_UPDATE_TOGGLE:
		CGetSetOptions::SetQuickTapAutoCheckUpdate(!CGetSetOptions::GetQuickTapAutoCheckUpdate());
		Invalidate(FALSE);
		break;
	default:
		break;
	}
}

void CQuickTapAboutWnd::OnKeyDown(UINT nChar, UINT /*nRepCnt*/, UINT /*nFlags*/)
{
	if (nChar == VK_ESCAPE)
	{
		DestroyWindow();
	}
}

void CQuickTapAboutWnd::OnDestroy()
{
	if (s_pAboutWnd == this)
	{
		s_pAboutWnd = NULL;
	}
	CWnd::OnDestroy();
	delete this;
}

void CQuickTapAboutWnd::DrawNavIcon(Gdiplus::Graphics& g, int page, const CRect& rcIcon, bool active)
{
	Gdiplus::Color col = active ? Gdiplus::Color(255, 22, 152, 92) : Gdiplus::Color(255, 72, 80, 96);
	Gdiplus::Pen pen(col, (float)max(1, S(14)) / 10.0f);
	pen.SetStartCap(Gdiplus::LineCapRound);
	pen.SetEndCap(Gdiplus::LineCapRound);
	Gdiplus::SolidBrush brush(col);

	float cx = (float)(rcIcon.left + rcIcon.right) / 2.0f;
	float cy = (float)(rcIcon.top + rcIcon.bottom) / 2.0f;
	float r = (float)min(rcIcon.Width(), rcIcon.Height()) * 0.42f;

	if (page == OPT_PAGE_GENERAL)
	{
		// Three horizontal slider lines (matching Mica "常规" icon)
		float x1 = cx - r;
		float x2 = cx + r;
		float yTop = cy - r * 0.65f;
		float yMid = cy;
		float yBot = cy + r * 0.65f;
		g.DrawLine(&pen, x1, yTop, x2, yTop);
		g.DrawLine(&pen, x1, yMid, x2, yMid);
		g.DrawLine(&pen, x1, yBot, x2, yBot);
		float tick = r * 0.25f;
		g.DrawLine(&pen, cx - r * 0.35f, yTop - tick, cx - r * 0.35f, yTop + tick);
		g.DrawLine(&pen, cx + r * 0.35f, yMid - tick, cx + r * 0.35f, yMid + tick);
		g.DrawLine(&pen, cx - r * 0.15f, yBot - tick, cx - r * 0.15f, yBot + tick);
	}
	else if (page == OPT_PAGE_QUICKTAP)
	{
		// Lightning bolt icon for QuickTap
		Gdiplus::PointF pts[6] = {
			Gdiplus::PointF(cx + r * 0.15f, cy - r * 0.95f),
			Gdiplus::PointF(cx - r * 0.65f, cy + r * 0.08f),
			Gdiplus::PointF(cx + r * 0.02f, cy + r * 0.08f),
			Gdiplus::PointF(cx - r * 0.18f, cy + r * 0.95f),
			Gdiplus::PointF(cx + r * 0.65f, cy - r * 0.08f),
			Gdiplus::PointF(cx - r * 0.02f, cy - r * 0.08f)
		};
		g.DrawPolygon(&pen, pts, 6);
	}
	else
	{
		// Circle with "i" icon (matching Mica "关于" icon)
		g.DrawEllipse(&pen, cx - r, cy - r, r * 2.0f, r * 2.0f);
		float dotR = max(1.0f, r * 0.14f);
		g.FillEllipse(&brush, cx - dotR, cy - r * 0.50f - dotR, dotR * 2.0f, dotR * 2.0f);
		g.DrawLine(&pen, cx, cy - r * 0.10f, cx, cy + r * 0.52f);
	}
}

void CQuickTapAboutWnd::OnPaint()
{
	CPaintDC dc(this);
	CRect rc;
	GetClientRect(&rc);

	m_hitZones.clear();

	CDC memDC;
	memDC.CreateCompatibleDC(&dc);
	CBitmap bmp;
	bmp.CreateCompatibleBitmap(&dc, rc.Width(), rc.Height());
	CBitmap* pOldBmp = memDC.SelectObject(&bmp);

	const int sidebarW = S(158);
	CRect rcSidebar(0, 0, sidebarW, rc.Height());
	CRect rcContent(sidebarW, 0, rc.Width(), rc.Height());

	// Left sidebar (white) + right Mica canvas (soft light gray)
	memDC.FillSolidRect(&rcSidebar, RGB(255, 255, 255));
	memDC.FillSolidRect(&rcContent, RGB(246, 247, 250));
	memDC.FillSolidRect(sidebarW - 1, 0, 1, rc.Height(), RGB(236, 239, 245));

	Gdiplus::Graphics g(memDC.GetSafeHdc());
	g.SetSmoothingMode(Gdiplus::SmoothingModeAntiAlias);
	memDC.SetBkMode(TRANSPARENT);

	auto addHit = [&](int id, const CRect& r, bool disabled = false) {
		HitZone hz;
		hz.id = id;
		hz.rect = r;
		hz.disabled = disabled;
		m_hitZones.push_back(hz);
	};

	// --- Left Sidebar Header ---
	int hdrY = S(16);
	int hdrIconSz = S(20);
	if (m_hSmallIcon != NULL)
	{
		::DrawIconEx(memDC.GetSafeHdc(), S(16), hdrY + S(2), m_hSmallIcon, hdrIconSz, hdrIconSz, 0, NULL, DI_NORMAL);
	}
	CFont* pOldFont = memDC.SelectObject(&m_fontNavHeader);
	memDC.SetTextColor(RGB(28, 34, 46));
	CRect rcHdrTxt(S(44), hdrY, sidebarW - S(10), hdrY + S(24));
	memDC.DrawText(_T("Dittosd 选项"), &rcHdrTxt, DT_LEFT | DT_VCENTER | DT_SINGLELINE);

	// --- Left Sidebar Nav Items ---
	struct NavDef { int page; int hitId; const TCHAR* label; };
	const NavDef navs[3] = {
		{ OPT_PAGE_GENERAL,  HIT_NAV_GENERAL,  _T("常规") },
		{ OPT_PAGE_QUICKTAP, HIT_NAV_QUICKTAP, _T("快贴模式") },
		{ OPT_PAGE_ABOUT,    HIT_NAV_ABOUT,    _T("关于") }
	};

	int navY = S(56);
	int navH = S(36);
	int navGap = S(4);
	for (int i = 0; i < 3; ++i)
	{
		CRect rcNav(S(10), navY + i * (navH + navGap), sidebarW - S(10), navY + i * (navH + navGap) + navH);
		bool active = (m_activePage == navs[i].page);
		bool hovered = (m_hoverId == navs[i].hitId);
		if (active || hovered)
		{
			Gdiplus::GraphicsPath p;
			AddRoundedRectPath(p, (float)rcNav.left, (float)rcNav.top, (float)rcNav.Width(), (float)rcNav.Height(), (float)S(7));
			Gdiplus::SolidBrush br(active ? Gdiplus::Color(255, 238, 241, 246) : Gdiplus::Color(255, 245, 247, 250));
			g.FillPath(&br, &p);
		}
		CRect rcIcon(rcNav.left + S(10), rcNav.top + S(9), rcNav.left + S(28), rcNav.bottom - S(9));
		DrawNavIcon(g, navs[i].page, rcIcon, active);

		memDC.SelectObject(active ? &m_fontNavActive : &m_fontNav);
		memDC.SetTextColor(active ? RGB(20, 26, 36) : RGB(62, 70, 84));
		CRect rcLbl(rcIcon.right + S(10), rcNav.top, rcNav.right - S(8), rcNav.bottom);
		memDC.DrawText(navs[i].label, &rcLbl, DT_LEFT | DT_VCENTER | DT_SINGLELINE);

		addHit(navs[i].hitId, rcNav, false);
	}

	// --- Right Content Helpers ---
	const int contentL = sidebarW + S(22);
	const int contentR = rc.Width() - S(22);
	const int cardW = contentR - contentL;
	const float radius = (float)S(10);
	const int innerL = contentL + S(16);
	const int innerR = contentR - S(16);
	const int togW = S(38);
	const int togH = S(20);

	auto drawCard = [&](int y, int h) {
		Gdiplus::GraphicsPath path;
		AddRoundedRectPath(path, (float)contentL, (float)y, (float)cardW, (float)h, radius);
		Gdiplus::SolidBrush fill(Gdiplus::Color(255, 255, 255, 255));
		Gdiplus::Pen border(Gdiplus::Color(255, 228, 232, 239), 1.0f);
		g.FillPath(&fill, &path);
		g.DrawPath(&border, &path);
	};

	auto drawButton = [&](const CRect& r, const CString& label, bool hovered, bool disabled) {
		Gdiplus::GraphicsPath path;
		AddRoundedRectPath(path, (float)r.left, (float)r.top, (float)r.Width(), (float)r.Height(), (float)S(7));
		Gdiplus::Color bg = disabled ? Gdiplus::Color(255, 245, 246, 248)
			: (hovered ? Gdiplus::Color(255, 239, 245, 255) : Gdiplus::Color(255, 255, 255, 255));
		Gdiplus::Color bd = disabled ? Gdiplus::Color(255, 230, 232, 236)
			: (hovered ? Gdiplus::Color(255, 160, 195, 245) : Gdiplus::Color(255, 216, 220, 228));
		Gdiplus::SolidBrush fill(bg);
		Gdiplus::Pen pen(bd, 1.0f);
		g.FillPath(&fill, &path);
		g.DrawPath(&pen, &path);

		CFont* oldF = memDC.SelectObject(&m_fontBtn);
		memDC.SetTextColor(disabled ? RGB(160, 166, 176) : (hovered ? RGB(20, 90, 200) : RGB(45, 52, 64)));
		CRect rcTxt = r;
		memDC.DrawText(label, &rcTxt, DT_CENTER | DT_VCENTER | DT_SINGLELINE);
		memDC.SelectObject(oldF);
	};

	auto drawPill = [&](const CRect& r, const CString& label, bool selected, bool hovered) {
		Gdiplus::GraphicsPath path;
		AddRoundedRectPath(path, (float)r.left, (float)r.top, (float)r.Width(), (float)r.Height(), (float)S(6));
		Gdiplus::Color bg = selected
			? Gdiplus::Color(255, 232, 247, 239)
			: (hovered ? Gdiplus::Color(255, 242, 245, 250) : Gdiplus::Color(255, 255, 255, 255));
		Gdiplus::Color bd = selected
			? Gdiplus::Color(255, 22, 168, 98)
			: (hovered ? Gdiplus::Color(255, 180, 190, 206) : Gdiplus::Color(255, 216, 220, 228));
		Gdiplus::SolidBrush fill(bg);
		Gdiplus::Pen pen(bd, 1.0f);
		g.FillPath(&fill, &path);
		g.DrawPath(&pen, &path);

		CFont* oldF = memDC.SelectObject(&m_fontSmall);
		memDC.SetTextColor(selected ? RGB(16, 128, 72) : RGB(52, 60, 74));
		CRect rcTxt = r;
		memDC.DrawText(label, &rcTxt, DT_CENTER | DT_VCENTER | DT_SINGLELINE);
		memDC.SelectObject(oldF);
	};

	auto drawToggle = [&](const CRect& r, bool on, bool hovered) {
		Gdiplus::GraphicsPath tPath;
		AddRoundedRectPath(tPath, (float)r.left, (float)r.top,
			(float)r.Width(), (float)r.Height(), (float)r.Height() / 2.0f);
		Gdiplus::Color trackColor = on
			? (hovered ? Gdiplus::Color(255, 16, 152, 86) : Gdiplus::Color(255, 22, 168, 98))
			: (hovered ? Gdiplus::Color(255, 185, 192, 204) : Gdiplus::Color(255, 204, 210, 220));
		Gdiplus::SolidBrush trackBrush(trackColor);
		g.FillPath(&trackBrush, &tPath);

		float knobPad = (float)S(2);
		float knobD = (float)r.Height() - knobPad * 2.0f;
		float knobX = on ? ((float)r.right - knobPad - knobD) : ((float)r.left + knobPad);
		float knobY = (float)r.top + knobPad;
		Gdiplus::SolidBrush knobBrush(Gdiplus::Color(255, 255, 255, 255));
		g.FillEllipse(&knobBrush, knobX, knobY, knobD, knobD);
	};

	auto drawSectionLabel = [&](int y, const TCHAR* text) {
		memDC.SelectObject(&m_fontSmall);
		memDC.SetTextColor(RGB(115, 124, 140));
		CRect rcSec(contentL + S(4), y, contentR, y + S(18));
		memDC.DrawText(text, &rcSec, DT_LEFT | DT_VCENTER | DT_SINGLELINE);
		return rcSec.bottom;
	};

	// --- Page Title ---
	const TCHAR* pageTitle = (m_activePage == OPT_PAGE_GENERAL) ? _T("常规")
		: ((m_activePage == OPT_PAGE_QUICKTAP) ? _T("快贴模式") : _T("关于"));
	memDC.SelectObject(&m_fontPageTitle);
	memDC.SetTextColor(RGB(22, 28, 40));
	CRect rcPageTitle(contentL + S(2), S(16), contentR, S(44));
	memDC.DrawText(pageTitle, &rcPageTitle, DT_LEFT | DT_VCENTER | DT_SINGLELINE);

	// =========================================================================
	// Page 0: General (权限与启动)
	// =========================================================================
	if (m_activePage == OPT_PAGE_GENERAL)
	{
		int secBottom = drawSectionLabel(S(56), _T("权限与启动"));
		int cardY = secBottom + S(6);
		int cardH = S(96);
		drawCard(cardY, cardH);

		int r1Y = cardY + S(10);
		int r1H = S(34);
		memDC.SelectObject(&m_fontBody);
		memDC.SetTextColor(RGB(36, 42, 54));
		CRect rcAdmLbl(innerL, r1Y, innerR - S(136), r1Y + r1H);
		memDC.DrawText(_T("管理员权限运行"), &rcAdmLbl, DT_LEFT | DT_VCENTER | DT_SINGLELINE);

		bool isAdmin = CQuickTapUpdater::IsRunningAsAdmin();
		if (isAdmin)
		{
			memDC.SelectObject(&m_fontSmall);
			memDC.SetTextColor(RGB(22, 138, 78));
			CRect rcAdmOk(innerR - S(136), r1Y, innerR, r1Y + r1H);
			memDC.DrawText(_T("✓ 已以管理员权限运行"), &rcAdmOk, DT_RIGHT | DT_VCENTER | DT_SINGLELINE);
		}
		else
		{
			int btnW = S(122);
			int btnH = S(28);
			CRect rcBtn(innerR - btnW, r1Y + (r1H - btnH) / 2, innerR, r1Y + (r1H + btnH) / 2);
			drawButton(rcBtn, _T("以管理员身份重启"), m_hoverId == HIT_ADMIN_BTN, false);
			addHit(HIT_ADMIN_BTN, rcBtn, false);
		}

		int divY = r1Y + r1H + S(4);
		memDC.FillSolidRect(innerL, divY, innerR - innerL, 1, RGB(238, 241, 246));

		int r2Y = divY + S(5);
		int r2H = S(34);
		memDC.SelectObject(&m_fontBody);
		memDC.SetTextColor(RGB(36, 42, 54));
		CRect rcAutoLbl(innerL, r2Y, innerR - S(56), r2Y + r2H);
		memDC.DrawText(_T("管理员权限开机自启（免 UAC 弹窗）"), &rcAutoLbl, DT_LEFT | DT_VCENTER | DT_SINGLELINE);

		CRect rcAdmTog(innerR - togW, r2Y + (r2H - togH) / 2, innerR, r2Y + (r2H + togH) / 2);
		drawToggle(rcAdmTog, CGetSetOptions::GetQuickTapAdminAutoStart() != FALSE, m_hoverId == HIT_ADMIN_AUTO_TOGGLE);
		addHit(HIT_ADMIN_AUTO_TOGGLE, rcAdmTog, false);

		memDC.SelectObject(&m_fontSmall);
		memDC.SetTextColor(RGB(122, 130, 146));
		CRect rcHint(contentL + S(4), cardY + cardH + S(10), contentR - S(4), cardY + cardH + S(46));
		memDC.DrawText(_T("开启管理员权限后，可在任务管理器、管理员终端及 RustDesk 等提权窗口中正常触发快贴与粘贴。"),
			&rcHint, DT_LEFT | DT_WORDBREAK);
	}
	// =========================================================================
	// Page 1: QuickTap (快贴模式)
	// =========================================================================
	else if (m_activePage == OPT_PAGE_QUICKTAP)
	{
		const BOOL qtEnabled = CGetSetOptions::GetQuickTapEnabled();
		const long triggerKey = CGetSetOptions::GetQuickTapTriggerKey();
		const long itemsPerPage = CGetSetOptions::GetQuickTapItemsPerPage();
		const BOOL textAndImageOnly = CGetSetOptions::GetQuickTapTextAndImageOnly();
		const BOOL pastePlainText = CGetSetOptions::GetQuickTapPastePlainText();
		const long imgFileMode = CGetSetOptions::GetQuickTapImageFilePasteMode();

		// --- Card 1: 触发与显示 ---
		int sec1Bottom = drawSectionLabel(S(52), _T("触发与显示"));
		int c1Y = sec1Bottom + S(4);
		int c1H = S(162);
		drawCard(c1Y, c1H);

		// Row 1: Enable QuickTap
		int y = c1Y + S(8);
		int rowH = S(32);
		memDC.SelectObject(&m_fontBody);
		memDC.SetTextColor(RGB(36, 42, 54));
		CRect rcEnLbl(innerL, y, innerR - S(56), y + rowH);
		memDC.DrawText(_T("启用快贴模式"), &rcEnLbl, DT_LEFT | DT_VCENTER | DT_SINGLELINE);
		CRect rcEnTog(innerR - togW, y + (rowH - togH) / 2, innerR, y + (rowH + togH) / 2);
		drawToggle(rcEnTog, qtEnabled != FALSE, m_hoverId == HIT_QT_ENABLE_TOGGLE);
		addHit(HIT_QT_ENABLE_TOGGLE, rcEnTog, false);

		y += rowH + S(4);
		memDC.FillSolidRect(innerL, y, innerR - innerL, 1, RGB(238, 241, 246));
		y += S(6);

		// Row 2: Trigger Key (label + 5 pill buttons on second line for clean fit)
		memDC.SelectObject(&m_fontBody);
		memDC.SetTextColor(RGB(36, 42, 54));
		CRect rcKeyLbl(innerL, y, innerR, y + S(20));
		memDC.DrawText(_T("触发快捷键（双击）"), &rcKeyLbl, DT_LEFT | DT_VCENTER | DT_SINGLELINE);

		struct KeyOpt { long keyVal; int hitId; const TCHAR* text; int weight; };
		const KeyOpt keyOpts[5] = {
			{ QT_KEY_BACKTICK,  HIT_QT_KEY_BACKTICK,  _T("` (反引号)"), 22 },
			{ QT_KEY_SEMICOLON, HIT_QT_KEY_SEMICOLON, _T("; (分号)"),   19 },
			{ QT_KEY_CAPSLOCK,  HIT_QT_KEY_CAPSLOCK,  _T("CapsLock"),   23 },
			{ QT_KEY_COMMA,     HIT_QT_KEY_COMMA,     _T(", (逗号)"),   19 },
			{ QT_KEY_V,         HIT_QT_KEY_V,         _T("v"),          17 }
		};
		int pillGap = S(6);
		int availW = innerR - innerL - pillGap * 4;
		int pillY = y + S(24);
		int pillH = S(26);
		int curX = innerL;
		for (int i = 0; i < 5; ++i)
		{
			int w = (i == 4) ? (innerR - curX) : (availW * keyOpts[i].weight / 100);
			CRect rcPill(curX, pillY, curX + w, pillY + pillH);
			drawPill(rcPill, keyOpts[i].text, triggerKey == keyOpts[i].keyVal, m_hoverId == keyOpts[i].hitId);
			addHit(keyOpts[i].hitId, rcPill, false);
			curX += w + pillGap;
		}

		y = pillY + pillH + S(8);
		memDC.FillSolidRect(innerL, y, innerR - innerL, 1, RGB(238, 241, 246));
		y += S(6);

		// Row 3: Items per page (5..9)
		memDC.SelectObject(&m_fontBody);
		memDC.SetTextColor(RGB(36, 42, 54));
		CRect rcRowsLbl(innerL, y, innerL + S(120), y + S(28));
		memDC.DrawText(_T("每页显示条数"), &rcRowsLbl, DT_LEFT | DT_VCENTER | DT_SINGLELINE);

		int rowPillW = S(42);
		int rowPillH = S(24);
		int rowPillGap = S(6);
		int totalRowW = rowPillW * 5 + rowPillGap * 4;
		int rx = innerR - totalRowW;
		int ry = y + (S(28) - rowPillH) / 2;
		for (int n = 5; n <= 9; ++n)
		{
			int hitId = HIT_QT_ROWS_5 + (n - 5);
			CRect rcRp(rx, ry, rx + rowPillW, ry + rowPillH);
			CString lbl;
			lbl.Format(_T("%d 行"), n);
			drawPill(rcRp, lbl, itemsPerPage == n, m_hoverId == hitId);
			addHit(hitId, rcRp, false);
			rx += rowPillW + rowPillGap;
		}

		// --- Card 2: 内容与粘贴 ---
		int sec2Bottom = drawSectionLabel(c1Y + c1H + S(12), _T("内容与粘贴"));
		int c2Y = sec2Bottom + S(4);
		int c2H = S(130);
		drawCard(c2Y, c2H);

		int cy = c2Y + S(8);
		int cRowH = S(32);

		// Row 1: Text & image only
		memDC.SelectObject(&m_fontBody);
		memDC.SetTextColor(RGB(36, 42, 54));
		CRect rcTiLbl(innerL, cy, innerR - S(56), cy + cRowH);
		memDC.DrawText(_T("只显示文字和图片（含图片文件）"), &rcTiLbl, DT_LEFT | DT_VCENTER | DT_SINGLELINE);
		CRect rcTiTog(innerR - togW, cy + (cRowH - togH) / 2, innerR, cy + (cRowH + togH) / 2);
		drawToggle(rcTiTog, textAndImageOnly != FALSE, m_hoverId == HIT_QT_TEXT_IMG_TOGGLE);
		addHit(HIT_QT_TEXT_IMG_TOGGLE, rcTiTog, false);

		cy += cRowH + S(4);
		memDC.FillSolidRect(innerL, cy, innerR - innerL, 1, RGB(238, 241, 246));
		cy += S(5);

		// Row 2: Plain text
		memDC.SelectObject(&m_fontBody);
		memDC.SetTextColor(RGB(36, 42, 54));
		CRect rcPtLbl(innerL, cy, innerR - S(56), cy + cRowH);
		memDC.DrawText(_T("粘贴为纯文本（图片除外）"), &rcPtLbl, DT_LEFT | DT_VCENTER | DT_SINGLELINE);
		CRect rcPtTog(innerR - togW, cy + (cRowH - togH) / 2, innerR, cy + (cRowH + togH) / 2);
		drawToggle(rcPtTog, pastePlainText != FALSE, m_hoverId == HIT_QT_PLAIN_TEXT_TOGGLE);
		addHit(HIT_QT_PLAIN_TEXT_TOGGLE, rcPtTog, false);

		cy += cRowH + S(4);
		memDC.FillSolidRect(innerL, cy, innerR - innerL, 1, RGB(238, 241, 246));
		cy += S(5);

		// Row 3: Image file paste mode
		memDC.SelectObject(&m_fontBody);
		memDC.SetTextColor(RGB(36, 42, 54));
		CRect rcIfLbl(innerL, cy, innerR - S(176), cy + cRowH);
		memDC.DrawText(_T("图片文件粘贴方式"), &rcIfLbl, DT_LEFT | DT_VCENTER | DT_SINGLELINE);

		int ifBtnW = S(80);
		int ifBtnH = S(24);
		int ifBtnGap = S(8);
		int ifY = cy + (cRowH - ifBtnH) / 2;
		CRect rcIfPath(innerR - ifBtnW, ifY, innerR, ifY + ifBtnH);
		CRect rcIfImg(rcIfPath.left - ifBtnGap - ifBtnW, ifY, rcIfPath.left - ifBtnGap, ifY + ifBtnH);
		drawPill(rcIfImg, _T("粘贴图片"), imgFileMode == 0, m_hoverId == HIT_QT_IMGFILE_IMAGE);
		drawPill(rcIfPath, _T("粘贴路径"), imgFileMode == 1, m_hoverId == HIT_QT_IMGFILE_PATH);
		addHit(HIT_QT_IMGFILE_IMAGE, rcIfImg, false);
		addHit(HIT_QT_IMGFILE_PATH, rcIfPath, false);
	}
	// =========================================================================
	// Page 2: About (关于 & 更新，对齐 Mica 风格)
	// =========================================================================
	else
	{
		// --- Card 1: Hero App Info ---
		int card1Y = S(56);
		int card1H = S(178);
		drawCard(card1Y, card1H);

		int iconSize = S(44);
		int iconX = contentL + (cardW - iconSize) / 2;
		int iconY = card1Y + S(16);
		if (m_hAppIcon != NULL)
		{
			::DrawIconEx(memDC.GetSafeHdc(), iconX, iconY, m_hAppIcon, iconSize, iconSize, 0, NULL, DI_NORMAL);
		}

		memDC.SelectObject(&m_fontTitle);
		memDC.SetTextColor(RGB(24, 30, 42));
		CString titleStr;
		titleStr.Format(_T("Dittosd %s"), (LPCTSTR)m_verText);
		CRect rcTitle(contentL + S(12), iconY + iconSize + S(8), contentR - S(12), iconY + iconSize + S(32));
		memDC.DrawText(titleStr, &rcTitle, DT_CENTER | DT_VCENTER | DT_SINGLELINE);

		memDC.SelectObject(&m_fontSub);
		memDC.SetTextColor(RGB(82, 92, 108));
		CRect rcSub(contentL + S(12), rcTitle.bottom + S(2), contentR - S(12), rcTitle.bottom + S(22));
		memDC.DrawText(_T("轻量、高效的 Ditto 快贴增强定制版"), &rcSub, DT_CENTER | DT_VCENTER | DT_SINGLELINE);

		memDC.SelectObject(&m_fontSmall);
		memDC.SetTextColor(RGB(130, 138, 152));
		CRect rcAuthor(contentL + S(12), rcSub.bottom + S(1), contentR - S(12), rcSub.bottom + S(19));
		memDC.DrawText(_T("作者：yefire8411 · 快贴 / 悬停预览 / DPI 与远程适配"), &rcAuthor, DT_CENTER | DT_VCENTER | DT_SINGLELINE);

		int gitBtnW = S(156);
		int gitBtnH = S(28);
		CRect rcGit(contentL + (cardW - gitBtnW) / 2, rcAuthor.bottom + S(10),
			contentL + (cardW + gitBtnW) / 2, rcAuthor.bottom + S(10) + gitBtnH);
		drawButton(rcGit, _T("在 GitHub 查看项目"), m_hoverId == HIT_GITHUB_BTN, false);
		addHit(HIT_GITHUB_BTN, rcGit, false);

		// --- Section label: 更新 ---
		int secBottom = drawSectionLabel(card1Y + card1H + S(14), _T("更新"));

		// --- Card 2: Update Card ---
		int card2Y = secBottom + S(6);
		int card2H = S(92);
		drawCard(card2Y, card2H);

		int row1Y = card2Y + S(10);
		int row1H = S(32);
		memDC.SelectObject(&m_fontBody);
		memDC.SetTextColor(RGB(36, 42, 54));
		CString verLine;
		verLine.Format(_T("当前版本：%s"), (LPCTSTR)m_verText);
		CRect rcVer(innerL, row1Y, innerR - S(104), row1Y + row1H);
		memDC.DrawText(verLine, &rcVer, DT_LEFT | DT_VCENTER | DT_SINGLELINE);

		int chkW = S(90);
		int chkH = S(26);
		CRect rcChk(innerR - chkW, row1Y + (row1H - chkH) / 2, innerR, row1Y + (row1H + chkH) / 2);
		drawButton(rcChk, m_busy ? _T("检查中...") : _T("检查更新"), m_hoverId == HIT_CHECK_BTN, m_busy);
		addHit(HIT_CHECK_BTN, rcChk, m_busy);

		int div1Y = row1Y + row1H + S(5);
		memDC.FillSolidRect(innerL, div1Y, innerR - innerL, 1, RGB(238, 241, 246));

		int row2Y = div1Y + S(5);
		int row2H = S(32);
		memDC.SelectObject(&m_fontBody);
		memDC.SetTextColor(RGB(36, 42, 54));
		CRect rcAutoLbl(innerL, row2Y, innerR - S(56), row2Y + row2H);
		memDC.DrawText(_T("启动时自动检查更新"), &rcAutoLbl, DT_LEFT | DT_VCENTER | DT_SINGLELINE);

		CRect rcTog(innerR - togW, row2Y + (row2H - togH) / 2, innerR, row2Y + (row2H + togH) / 2);
		drawToggle(rcTog, CGetSetOptions::GetQuickTapAutoCheckUpdate() != FALSE, m_hoverId == HIT_AUTO_UPDATE_TOGGLE);
		addHit(HIT_AUTO_UPDATE_TOGGLE, rcTog, false);

		// Status text + thin progress bar outside below the white card
		int statusY = card2Y + card2H + S(10);
		memDC.SelectObject(&m_fontSmall);
		if (m_isError)
			memDC.SetTextColor(RGB(200, 56, 56));
		else if (m_isSuccess)
			memDC.SetTextColor(RGB(22, 138, 78));
		else
			memDC.SetTextColor(RGB(115, 124, 140));

		CRect rcStatus(contentL + S(6), statusY, contentR - S(6), statusY + S(18));
		memDC.DrawText(m_statusText, &rcStatus, DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_END_ELLIPSIS);

		if (m_progressPercent >= 0 || m_progressPercent == -2)
		{
			int barY = rcStatus.bottom + S(5);
			int barH = S(4);
			int barW = cardW - S(12);
			Gdiplus::GraphicsPath bgPath;
			AddRoundedRectPath(bgPath, (float)(contentL + S(6)), (float)barY, (float)barW, (float)barH, (float)barH / 2.0f);
			Gdiplus::SolidBrush bgBrush(Gdiplus::Color(255, 224, 230, 240));
			g.FillPath(&bgBrush, &bgPath);

			int fillW = (m_progressPercent == -2) ? (barW / 3) : (barW * min(100, m_progressPercent) / 100);
			if (fillW > barH)
			{
				Gdiplus::GraphicsPath fgPath;
				AddRoundedRectPath(fgPath, (float)(contentL + S(6)), (float)barY, (float)fillW, (float)barH, (float)barH / 2.0f);
				Gdiplus::SolidBrush fgBrush(Gdiplus::Color(255, 36, 122, 240));
				g.FillPath(&fgBrush, &fgPath);
			}
		}
	}

	memDC.SelectObject(pOldFont);
	dc.BitBlt(0, 0, rc.Width(), rc.Height(), &memDC, 0, 0, SRCCOPY);
	memDC.SelectObject(pOldBmp);
}

// ---------------------------------------------------------------------------
// Admin & Auto-Start Helpers
// ---------------------------------------------------------------------------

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

static CString EscapeXmlText(const CString& input)
{
	CString out;
	out.Preallocate(input.GetLength() + 16);
	for (int i = 0; i < input.GetLength(); ++i)
	{
		TCHAR ch = input[i];
		switch (ch)
		{
		case _T('&'):  out += _T("&amp;"); break;
		case _T('<'):  out += _T("&lt;"); break;
		case _T('>'):  out += _T("&gt;"); break;
		case _T('"'):  out += _T("&quot;"); break;
		case _T('\''): out += _T("&apos;"); break;
		default:       out.AppendChar(ch); break;
		}
	}
	return out;
}

static CString GetCurrentUserSidString()
{
	CString sidStr;
	HANDLE hToken = NULL;
	if (!::OpenProcessToken(::GetCurrentProcess(), TOKEN_QUERY, &hToken))
		return sidStr;

	DWORD len = 0;
	::GetTokenInformation(hToken, TokenUser, NULL, 0, &len);
	if (len > 0)
	{
		std::vector<BYTE> buf(len);
		if (::GetTokenInformation(hToken, TokenUser, buf.data(), len, &len))
		{
			TOKEN_USER* pUser = reinterpret_cast<TOKEN_USER*>(buf.data());
			LPTSTR rawSid = NULL;
			if (::ConvertSidToStringSid(pUser->User.Sid, &rawSid) && rawSid != NULL)
			{
				sidStr = rawSid;
				::LocalFree(rawSid);
			}
		}
	}
	::CloseHandle(hToken);
	return sidStr;
}

bool CQuickTapUpdater::SetAdminAutoStart(bool enable)
{
	TCHAR exePath[MAX_PATH] = {};
	if (::GetModuleFileName(NULL, exePath, MAX_PATH) == 0)
		return false;

	CString tempXmlPath;
	CString params;
	if (enable)
	{
		TCHAR tempDir[MAX_PATH] = {};
		if (::GetTempPath(MAX_PATH, tempDir) == 0)
			return false;

		tempXmlPath.Format(_T("%sdittosd_autostart_%lu.xml"), tempDir, ::GetCurrentProcessId());

		CString exeStr(exePath);
		CString workDir;
		int slash = exeStr.ReverseFind(_T('\\'));
		if (slash > 0)
		{
			workDir = exeStr.Left(slash);
		}

		CString userSid = GetCurrentUserSidString();
		CString userIdTag;
		if (!userSid.IsEmpty())
		{
			userIdTag.Format(_T("      <UserId>%s</UserId>\r\n"), (LPCTSTR)EscapeXmlText(userSid));
		}

		CString workDirTag;
		if (!workDir.IsEmpty())
		{
			workDirTag.Format(_T("      <WorkingDirectory>%s</WorkingDirectory>\r\n"), (LPCTSTR)EscapeXmlText(workDir));
		}

		CString xml;
		xml.Format(
			_T("<?xml version=\"1.0\" encoding=\"UTF-16\"?>\r\n")
			_T("<Task version=\"1.2\" xmlns=\"http://schemas.microsoft.com/windows/2004/02/mit/task\">\r\n")
			_T("  <RegistrationInfo>\r\n")
			_T("    <Description>Start Dittosd with elevated privileges at logon without UAC prompt</Description>\r\n")
			_T("  </RegistrationInfo>\r\n")
			_T("  <Triggers>\r\n")
			_T("    <LogonTrigger>\r\n")
			_T("      <Enabled>true</Enabled>\r\n")
			_T("    </LogonTrigger>\r\n")
			_T("  </Triggers>\r\n")
			_T("  <Principals>\r\n")
			_T("    <Principal id=\"Author\">\r\n")
			_T("%s")
			_T("      <LogonType>InteractiveToken</LogonType>\r\n")
			_T("      <RunLevel>HighestAvailable</RunLevel>\r\n")
			_T("    </Principal>\r\n")
			_T("  </Principals>\r\n")
			_T("  <Settings>\r\n")
			_T("    <MultipleInstancesPolicy>IgnoreNew</MultipleInstancesPolicy>\r\n")
			_T("    <DisallowStartIfOnBatteries>false</DisallowStartIfOnBatteries>\r\n")
			_T("    <StopIfGoingOnBatteries>false</StopIfGoingOnBatteries>\r\n")
			_T("    <AllowHardTerminate>true</AllowHardTerminate>\r\n")
			_T("    <StartWhenAvailable>true</StartWhenAvailable>\r\n")
			_T("    <RunOnlyIfNetworkAvailable>false</RunOnlyIfNetworkAvailable>\r\n")
			_T("    <IdleSettings>\r\n")
			_T("      <StopOnIdleEnd>false</StopOnIdleEnd>\r\n")
			_T("      <RestartOnIdle>false</RestartOnIdle>\r\n")
			_T("    </IdleSettings>\r\n")
			_T("    <AllowStartOnDemand>true</AllowStartOnDemand>\r\n")
			_T("    <Enabled>true</Enabled>\r\n")
			_T("    <Hidden>false</Hidden>\r\n")
			_T("    <RunOnlyIfIdle>false</RunOnlyIfIdle>\r\n")
			_T("    <WakeToRun>false</WakeToRun>\r\n")
			_T("    <ExecutionTimeLimit>PT0S</ExecutionTimeLimit>\r\n")
			_T("    <Priority>7</Priority>\r\n")
			_T("  </Settings>\r\n")
			_T("  <Actions Context=\"Author\">\r\n")
			_T("    <Exec>\r\n")
			_T("      <Command>%s</Command>\r\n")
			_T("%s")
			_T("    </Exec>\r\n")
			_T("  </Actions>\r\n")
			_T("</Task>\r\n"),
			(LPCTSTR)userIdTag,
			(LPCTSTR)EscapeXmlText(exeStr),
			(LPCTSTR)workDirTag);

		CStringW xmlW(xml);
		HANDLE hXml = ::CreateFile(tempXmlPath, GENERIC_WRITE, 0, NULL, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, NULL);
		if (hXml == INVALID_HANDLE_VALUE)
			return false;

		const WORD bom = 0xFEFF;
		DWORD written = 0;
		BOOL writeOk = ::WriteFile(hXml, &bom, sizeof(bom), &written, NULL) &&
			::WriteFile(hXml, (LPCWSTR)xmlW, (DWORD)(xmlW.GetLength() * sizeof(wchar_t)), &written, NULL);
		::CloseHandle(hXml);

		if (!writeOk)
		{
			::DeleteFile(tempXmlPath);
			return false;
		}

		params.Format(_T("/Create /TN \"DittosdAdminAutoStart\" /XML \"%s\" /F"), (LPCTSTR)tempXmlPath);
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
	{
		if (!tempXmlPath.IsEmpty())
			::DeleteFile(tempXmlPath);
		return false;
	}

	DWORD exitCode = 1;
	if (sei.hProcess != NULL)
	{
		::WaitForSingleObject(sei.hProcess, 15000);
		::GetExitCodeProcess(sei.hProcess, &exitCode);
		::CloseHandle(sei.hProcess);
	}

	if (!tempXmlPath.IsEmpty())
	{
		::DeleteFile(tempXmlPath);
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

// ---------------------------------------------------------------------------
// Version & Update Logic
// ---------------------------------------------------------------------------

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

static void PushAboutStatus(const CString& text, int progressPercent, bool busy, bool isError = false, bool isSuccess = false)
{
	CQuickTapAboutWnd* pWnd = s_pAboutWnd;
	if (pWnd != NULL && ::IsWindow(pWnd->GetSafeHwnd()))
	{
		pWnd->PostStatus(text, progressPercent, busy, isError, isSuccess);
	}
}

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
			outErr.Format(_T("GitHub 返回异常 HTTP %lu"), statusCode);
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
	bool reportUi, const CString& verText, CString& outErr)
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
		outErr.Format(_T("初始化下载失败 (错误码 %lu)"), ::GetLastError());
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
			DWORD avail = 0;
			if (!::WinHttpQueryDataAvailable(hRequest, &avail))
			{
				outErr.Format(_T("下载中断 (错误码 %lu)"), ::GetLastError());
				ok = FALSE;
				break;
			}
			if (avail == 0)
				break;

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

				if (reportUi)
				{
					DWORD now = ::GetTickCount();
					if (now - lastUiTick >= 100)
					{
						lastUiTick = now;
						if (contentLength > 0)
						{
							int pct = (int)((totalBytes * 100) / contentLength);
							if (pct > 100) pct = 100;
							CString status;
							status.Format(_T("正在下载 %s... %d%% (%.2f / %.2f MB)"),
								(LPCTSTR)verText, pct,
								(double)totalBytes / (1024.0 * 1024.0),
								(double)contentLength / (1024.0 * 1024.0));
							PushAboutStatus(status, pct, true);
						}
						else
						{
							CString status;
							status.Format(_T("正在下载 %s... %.2f MB"),
								(LPCTSTR)verText, (double)totalBytes / (1024.0 * 1024.0));
							PushAboutStatus(status, -2, true);
						}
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
		PushAboutStatus(_T("正在检查或下载更新中，请稍候..."), -2, true);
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

UINT AFX_CDECL CQuickTapUpdater::UpdateWorkerThread(LPVOID pParam)
{
	HWND mainHwnd = (HWND)pParam;

	PushAboutStatus(_T("正在检查更新..."), -2, true);

	std::string tagName;
	CString errMsg;
	if (!FetchLatestTagViaRedirect(tagName, errMsg))
	{
		CString failText;
		failText.Format(_T("检查失败：%s"), (LPCTSTR)errMsg);
		PushAboutStatus(failText, -1, false, true, false);
		::InterlockedExchange(&s_updateCheckInProgress, 0);
		return 0;
	}

	int remMaj = 0, remMin = 0, remPat = 0;
	if (!ParseVersionTriplet(tagName, remMaj, remMin, remPat))
	{
		PushAboutStatus(_T("检查失败：无法解析远程版本号"), -1, false, true, false);
		::InterlockedExchange(&s_updateCheckInProgress, 0);
		return 0;
	}

	int curMaj = 0, curMin = 0, curPat = 0;
	CString curVerText = _T("未知");
	GetCurrentExeVersion(curMaj, curMin, curPat, curVerText);

	CString remVerText(tagName.c_str());
	if (CompareVersions(curMaj, curMin, curPat, remMaj, remMin, remPat) >= 0)
	{
		CString okText;
		okText.Format(_T("✓ 当前已是最新版本（%s）"), (LPCTSTR)curVerText);
		PushAboutStatus(okText, -1, false, false, true);
		::InterlockedExchange(&s_updateCheckInProgress, 0);
		return 0;
	}

	CString foundText;
	foundText.Format(_T("发现新版本 %s（当前 %s）"), (LPCTSTR)remVerText, (LPCTSTR)curVerText);
	PushAboutStatus(foundText, -1, true, false, true);

	CString prompt;
	prompt.Format(_T("发现新版本 %s（当前版本 %s）。\n\n是否立即下载并自动更新重启？"),
		(LPCTSTR)remVerText, (LPCTSTR)curVerText);
	HWND parentHwnd = (s_pAboutWnd != NULL && ::IsWindow(s_pAboutWnd->GetSafeHwnd())) ? s_pAboutWnd->GetSafeHwnd() : NULL;
	if (::MessageBox(parentHwnd, prompt, _T("Dittosd 发现新版本"), MB_YESNO | MB_ICONQUESTION | MB_TOPMOST) != IDYES)
	{
		CString skipText;
		skipText.Format(_T("有可用新版本 %s（当前 %s）"), (LPCTSTR)remVerText, (LPCTSTR)curVerText);
		PushAboutStatus(skipText, -1, false, false, true);
		::InterlockedExchange(&s_updateCheckInProgress, 0);
		return 0;
	}

	CString dlStart;
	dlStart.Format(_T("正在下载 %s... 0%%"), (LPCTSTR)remVerText);
	PushAboutStatus(dlStart, 0, true);

	TCHAR tempDir[MAX_PATH] = {};
	::GetTempPath(MAX_PATH, tempDir);
	CString tempExe;
	tempExe.Format(_T("%sDittosd_update_%s.exe"), tempDir, (LPCTSTR)remVerText);

	std::string urlA = "https://github.com/yefire8411/Dittosd/releases/download/" + tagName + "/Ditto.exe";
	std::wstring wExeUrl(urlA.begin(), urlA.end());

	CString dlErr;
	if (!WinHttpDownloadFile(wExeUrl, tempExe, true, remVerText, dlErr) || !VerifyDownloadedExe(tempExe))
	{
		::DeleteFile(tempExe);
		PushAboutStatus(dlErr.IsEmpty() ? _T("下载文件校验未通过，已保留当前版本") : dlErr, -1, false, true, false);
		::InterlockedExchange(&s_updateCheckInProgress, 0);
		return 0;
	}

	PushAboutStatus(_T("校验通过，正在自动替换并重启..."), 100, true, false, true);

	TCHAR currentExe[MAX_PATH] = {};
	::GetModuleFileName(NULL, currentExe, MAX_PATH);
	bool needElevation = !CanWriteToDirectory(currentExe);

	if (!LaunchSelfUpdateScript(currentExe, tempExe, needElevation))
	{
		::DeleteFile(tempExe);
		PushAboutStatus(_T("启动更新脚本失败（可能是取消了权限授权）"), -1, false, true, false);
		::InterlockedExchange(&s_updateCheckInProgress, 0);
		return 0;
	}

	::InterlockedExchange(&s_updateCheckInProgress, 0);
	if (s_pAboutWnd != NULL && ::IsWindow(s_pAboutWnd->GetSafeHwnd()))
	{
		::PostMessage(s_pAboutWnd->GetSafeHwnd(), WM_CLOSE, 0, 0);
	}
	if (mainHwnd != NULL && ::IsWindow(mainHwnd))
	{
		::PostMessage(mainHwnd, WM_CLOSE, 0, 0);
	}
	return 0;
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
	if (!WinHttpDownloadFile(wExeUrl, tempExe, false, remVerText, dlErr) || !VerifyDownloadedExe(tempExe))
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

void CQuickTapUpdater::ShowAboutDialog(HWND mainHwnd)
{
	if (s_pAboutWnd != NULL && ::IsWindow(s_pAboutWnd->GetSafeHwnd()))
	{
		s_pAboutWnd->ShowWindow(SW_SHOW);
		s_pAboutWnd->SetForegroundWindow();
		return;
	}

	int maj = 0, minv = 0, pat = 0;
	CString verText = _T("v3.25");
	GetCurrentExeVersion(maj, minv, pat, verText);

	CQuickTapAboutWnd* pWnd = new CQuickTapAboutWnd();
	if (pWnd->CreateAndShow(mainHwnd, verText))
	{
		s_pAboutWnd = pWnd;
	}
	else
	{
		delete pWnd;
	}
}

void CQuickTapUpdater::RefreshAboutDialog()
{
	if (s_pAboutWnd != NULL && ::IsWindow(s_pAboutWnd->GetSafeHwnd()))
	{
		s_pAboutWnd->Invalidate(FALSE);
	}
}
