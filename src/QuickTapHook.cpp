#include "stdafx.h"
#include "CP_Main.h"
#include "QuickTapHook.h"

static const DWORD QUICKTAP_DOUBLE_TAP_MS = 350;

CQuickTapHook* CQuickTapHook::s_instance = NULL;

CQuickTapHook::CQuickTapHook()
	: m_hKeyboardHook(NULL)
	, m_hMouseHook(NULL)
	, m_targetHwnd(NULL)
	, m_popupHwnd(NULL)
	, m_enabled(true)
	, m_popupVisible(false)
	, m_triggerKey(QT_KEY_BACKTICK)
	, m_triggerVk(VK_OEM_3)
	, m_triggerKeyDown(false)
	, m_lastTapUpTick(0)
	, m_waitingSecondTap(false)
	, m_swallowTriggerRelease(false)
{
}

CQuickTapHook::~CQuickTapHook()
{
	Uninstall();
}

UINT CQuickTapHook::TriggerKeyToVk(long triggerKey)
{
	switch (triggerKey)
	{
	case QT_KEY_CAPSLOCK:  return VK_CAPITAL;
	case QT_KEY_COMMA:     return VK_OEM_COMMA;
	case QT_KEY_SEMICOLON: return VK_OEM_1;
	case QT_KEY_V:         return 'V';
	case QT_KEY_BACKTICK:
	default:               return VK_OEM_3;
	}
}

bool CQuickTapHook::TriggerKeyNeedsCleanup(long triggerKey)
{
	return triggerKey != QT_KEY_CAPSLOCK;
}

bool CQuickTapHook::Install(HWND targetHwnd)
{
	Uninstall();

	m_targetHwnd = targetHwnd;
	s_instance = this;

	HINSTANCE hInst = AfxGetInstanceHandle();
	m_hKeyboardHook = ::SetWindowsHookEx(WH_KEYBOARD_LL, LowLevelKeyboardProc, hInst, 0);
	m_hMouseHook = ::SetWindowsHookEx(WH_MOUSE_LL, LowLevelMouseProc, hInst, 0);

	return m_hKeyboardHook != NULL;
}

void CQuickTapHook::Uninstall()
{
	if (m_hKeyboardHook != NULL)
	{
		::UnhookWindowsHookEx(m_hKeyboardHook);
		m_hKeyboardHook = NULL;
	}
	if (m_hMouseHook != NULL)
	{
		::UnhookWindowsHookEx(m_hMouseHook);
		m_hMouseHook = NULL;
	}
	if (s_instance == this)
	{
		s_instance = NULL;
	}
	m_popupVisible = false;
	m_popupHwnd = NULL;
	m_swallowTriggerRelease = false;
	ResetTapState();
}

void CQuickTapHook::SetEnabled(bool enabled)
{
	m_enabled = enabled;
	m_swallowTriggerRelease = false;
	ResetTapState();
}

void CQuickTapHook::SetTriggerKey(long triggerKey)
{
	m_triggerKey = triggerKey;
	m_triggerVk = TriggerKeyToVk(triggerKey);
	m_swallowTriggerRelease = false;
	ResetTapState();
}

void CQuickTapHook::SetPopupVisible(bool visible, HWND popupHwnd)
{
	m_popupVisible = visible;
	m_popupHwnd = visible ? popupHwnd : NULL;
	if (!visible)
	{
		ResetTapState();
	}
}

void CQuickTapHook::ResetTapState()
{
	m_triggerKeyDown = false;
	m_lastTapUpTick = 0;
	m_waitingSecondTap = false;
}

bool CQuickTapHook::IsModifierPressed()
{
	return ((::GetAsyncKeyState(VK_CONTROL) & 0x8000) != 0) ||
		((::GetAsyncKeyState(VK_MENU) & 0x8000) != 0) ||
		((::GetAsyncKeyState(VK_SHIFT) & 0x8000) != 0) ||
		((::GetAsyncKeyState(VK_LWIN) & 0x8000) != 0) ||
		((::GetAsyncKeyState(VK_RWIN) & 0x8000) != 0);
}

bool CQuickTapHook::IsModifierVk(DWORD vk)
{
	return vk == VK_SHIFT || vk == VK_LSHIFT || vk == VK_RSHIFT ||
		vk == VK_CONTROL || vk == VK_LCONTROL || vk == VK_RCONTROL ||
		vk == VK_MENU || vk == VK_LMENU || vk == VK_RMENU ||
		vk == VK_LWIN || vk == VK_RWIN;
}

LRESULT CALLBACK CQuickTapHook::LowLevelKeyboardProc(int nCode, WPARAM wParam, LPARAM lParam)
{
	if (nCode == HC_ACTION && s_instance != NULL && lParam != 0)
	{
		const KBDLLHOOKSTRUCT* pKb = reinterpret_cast<const KBDLLHOOKSTRUCT*>(lParam);
		LRESULT res = s_instance->HandleKeyboard(wParam, pKb);
		if (res != 0)
		{
			return res;
		}
	}
	return ::CallNextHookEx(NULL, nCode, wParam, lParam);
}

LRESULT CALLBACK CQuickTapHook::LowLevelMouseProc(int nCode, WPARAM wParam, LPARAM lParam)
{
	if (nCode == HC_ACTION && s_instance != NULL && lParam != 0)
	{
		const MSLLHOOKSTRUCT* pMs = reinterpret_cast<const MSLLHOOKSTRUCT*>(lParam);
		s_instance->HandleMouse(wParam, pMs);
	}
	return ::CallNextHookEx(NULL, nCode, wParam, lParam);
}

LRESULT CQuickTapHook::HandleMouse(WPARAM wParam, const MSLLHOOKSTRUCT* pMs)
{
	if (!m_popupVisible || m_popupHwnd == NULL || !::IsWindow(m_popupHwnd))
	{
		return 0;
	}

	if (wParam == WM_LBUTTONDOWN || wParam == WM_RBUTTONDOWN || wParam == WM_MBUTTONDOWN)
	{
		CRect rcPopup;
		if (::GetWindowRect(m_popupHwnd, &rcPopup))
		{
			CPoint pt(pMs->pt.x, pMs->pt.y);
			if (!rcPopup.PtInRect(pt))
			{
				m_popupVisible = false;
				if (m_targetHwnd != NULL)
				{
					::PostMessage(m_targetHwnd, WM_QUICKTAP_CLOSE, 0, 0);
				}
			}
		}
	}
	return 0;
}

LRESULT CQuickTapHook::HandleKeyboard(WPARAM wParam, const KBDLLHOOKSTRUCT* pKb)
{
	// Ignore only synthetic keys injected by QuickTap itself (e.g. Backspace/Esc cleanup),
	// so remote desktop tools (RustDesk/RDP/ToDesk/AnyDesk) forwarding keystrokes via
	// SendInput (LLKHF_INJECTED) on the controlled host can still trigger and operate QuickTap.
	if ((pKb->flags & LLKHF_INJECTED) != 0 && pKb->dwExtraInfo == QUICKTAP_INJECTED_EXTRA_INFO)
	{
		return 0;
	}

	const bool isKeyDown = (wParam == WM_KEYDOWN || wParam == WM_SYSKEYDOWN);
	const bool isKeyUp = (wParam == WM_KEYUP || wParam == WM_SYSKEYUP);
	const DWORD vk = pKb->vkCode;

	// Swallow auto-repeats and the matching key-up of the swallowed 2nd trigger tap
	if (m_swallowTriggerRelease)
	{
		if (vk == m_triggerVk)
		{
			if (isKeyUp)
			{
				m_swallowTriggerRelease = false;
			}
			return 1;
		}
		if (isKeyDown && (::GetAsyncKeyState(m_triggerVk) & 0x8000) == 0)
		{
			m_swallowTriggerRelease = false;
		}
	}

	// When QuickTap popup is visible, intercept navigation/selection keys
	if (m_popupVisible)
	{
		if (isKeyUp)
		{
			// Swallow key-up for intercepted keys? Keep key-up pass-through safe except trigger key
			return 0;
		}
		if (!isKeyDown)
		{
			return 0;
		}

		if (IsModifierVk(vk))
		{
			return 0;
		}

		WPARAM action = 0;
		if (!IsModifierPressed())
		{
			if (vk >= '1' && vk <= '9')
			{
				action = QT_ACT_SELECT_1 + (vk - '1');
			}
			else if (vk >= VK_NUMPAD1 && vk <= VK_NUMPAD9)
			{
				action = QT_ACT_SELECT_1 + (vk - VK_NUMPAD1);
			}
			else if (vk == VK_SPACE || vk == VK_RETURN)
			{
				action = QT_ACT_CONFIRM;
			}
			else if (vk == VK_UP)
			{
				action = QT_ACT_UP;
			}
			else if (vk == VK_DOWN)
			{
				action = QT_ACT_DOWN;
			}
			else if (vk == VK_OEM_MINUS || vk == VK_PRIOR || vk == VK_LEFT)
			{
				action = QT_ACT_PREV_PAGE;
			}
			else if (vk == VK_OEM_PLUS || vk == VK_NEXT || vk == VK_RIGHT)
			{
				action = QT_ACT_NEXT_PAGE;
			}
			else if (vk == VK_ESCAPE)
			{
				action = QT_ACT_CANCEL;
			}
			else if (vk == VK_TAB)
			{
				action = QT_ACT_OPEN_SEARCH;
			}
		}

		if (action != 0)
		{
			if (action == QT_ACT_CANCEL || action == QT_ACT_CONFIRM ||
				action == QT_ACT_OPEN_SEARCH ||
				(action >= QT_ACT_SELECT_1 && action <= QT_ACT_SELECT_9))
			{
				m_popupVisible = false;
			}
			if (m_targetHwnd != NULL)
			{
				::PostMessage(m_targetHwnd, WM_QUICKTAP_ACTION, action, 0);
			}
			return 1; // Consume key
		}

		// Any other key: dismiss popup and pass key through so normal typing is uninterrupted
		m_popupVisible = false;
		if (m_targetHwnd != NULL)
		{
			::PostMessage(m_targetHwnd, WM_QUICKTAP_CLOSE, 0, 0);
		}
		return 0;
	}

	// Popup is not visible: monitor double-tap of trigger key
	if (!m_enabled || m_targetHwnd == NULL)
	{
		return 0;
	}

	if (vk != m_triggerVk)
	{
		if (isKeyDown)
		{
			ResetTapState();
		}
		return 0;
	}

	if (IsModifierPressed())
	{
		ResetTapState();
		return 0;
	}

	// Do not trigger while Ditto's own main QuickPaste window is open
	if (theApp.m_bShowingQuickPaste)
	{
		ResetTapState();
		return 0;
	}

	if (isKeyDown)
	{
		// Filter auto-repeat while key is held down
		if (m_triggerKeyDown)
		{
			return 0;
		}
		m_triggerKeyDown = true;

		DWORD now = ::GetTickCount();
		if (m_waitingSecondTap && (now - m_lastTapUpTick) <= QUICKTAP_DOUBLE_TAP_MS)
		{
			// Double-tap detected!
			// For CapsLock: pass through so the 2nd press restores the original CapsLock toggle state.
			// For symbol/letter keys: swallow the 2nd press/release so IMEs don't combine the pair
			// (e.g. '``' -> '·'), leaving only the 1st key to be cleaned up on paste.
			ResetTapState();
			const bool swallowSecondTap = TriggerKeyNeedsCleanup(m_triggerKey);
			if (swallowSecondTap)
			{
				m_swallowTriggerRelease = true;
			}
			::PostMessage(m_targetHwnd, WM_QUICKTAP_TRIGGER, (WPARAM)m_triggerKey, 0);
			return swallowSecondTap ? 1 : 0;
		}
		return 0;
	}

	if (isKeyUp)
	{
		if (m_triggerKeyDown)
		{
			m_triggerKeyDown = false;
			m_lastTapUpTick = ::GetTickCount();
			m_waitingSecondTap = true;
		}
		return 0;
	}

	return 0;
}
