#pragma once

#define WM_QUICKTAP_TRIGGER (WM_APP + 210)
#define WM_QUICKTAP_ACTION  (WM_APP + 211)
#define WM_QUICKTAP_CLOSE   (WM_APP + 212)

// ExtraInfo tag for synthetic keys injected by QuickTap itself (Backspace/Esc cleanup)
static const ULONG_PTR QUICKTAP_INJECTED_EXTRA_INFO = (ULONG_PTR)0x44545154UL; // 'DTQT'

enum QuickTapTriggerKey : long
{
	QT_KEY_SEMICOLON = 0, // ';' (VK_OEM_1)
	QT_KEY_CAPSLOCK  = 1, // CapsLock (VK_CAPITAL)
	QT_KEY_COMMA     = 2, // ',' (VK_OEM_COMMA)
	QT_KEY_BACKTICK  = 3, // '`' (VK_OEM_3) - default
	QT_KEY_V         = 4  // 'v' ('V')
};

enum QuickTapAction : WPARAM
{
	QT_ACT_SELECT_1 = 1,
	QT_ACT_SELECT_2 = 2,
	QT_ACT_SELECT_3 = 3,
	QT_ACT_SELECT_4 = 4,
	QT_ACT_SELECT_5 = 5,
	QT_ACT_SELECT_6 = 6,
	QT_ACT_SELECT_7 = 7,
	QT_ACT_SELECT_8 = 8,
	QT_ACT_SELECT_9 = 9,
	QT_ACT_CONFIRM  = 10,
	QT_ACT_UP       = 11,
	QT_ACT_DOWN     = 12,
	QT_ACT_PREV_PAGE = 13,
	QT_ACT_NEXT_PAGE = 14,
	QT_ACT_CANCEL   = 15,
	QT_ACT_OPEN_SEARCH = 16
};

class CQuickTapHook
{
public:
	CQuickTapHook();
	~CQuickTapHook();

	bool Install(HWND targetHwnd);
	void Uninstall();

	void SetEnabled(bool enabled);
	void SetTriggerKey(long triggerKey);
	void SetPopupVisible(bool visible, HWND popupHwnd);

	static UINT TriggerKeyToVk(long triggerKey);
	static bool TriggerKeyNeedsCleanup(long triggerKey);

private:
	static LRESULT CALLBACK LowLevelKeyboardProc(int nCode, WPARAM wParam, LPARAM lParam);
	static LRESULT CALLBACK LowLevelMouseProc(int nCode, WPARAM wParam, LPARAM lParam);

	LRESULT HandleKeyboard(WPARAM wParam, const KBDLLHOOKSTRUCT* pKb);
	LRESULT HandleMouse(WPARAM wParam, const MSLLHOOKSTRUCT* pMs);
	void ResetTapState();
	static bool IsModifierPressed();
	static bool IsModifierVk(DWORD vk);

	static CQuickTapHook* s_instance;

	HHOOK m_hKeyboardHook;
	HHOOK m_hMouseHook;
	HWND m_targetHwnd;
	HWND m_popupHwnd;
	bool m_enabled;
	bool m_popupVisible;
	long m_triggerKey;
	UINT m_triggerVk;

	bool m_triggerKeyDown;
	DWORD m_lastTapUpTick;
	bool m_waitingSecondTap;
	bool m_swallowTriggerRelease;
};
