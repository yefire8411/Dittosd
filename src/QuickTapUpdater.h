#pragma once

class CQuickTapUpdater
{
public:
	static bool IsRunningAsAdmin();
	static bool RestartAsAdmin(HWND mainHwnd);
	static bool SetAdminAutoStart(bool enable);
	static void CheckForUpdatesAsync(HWND mainHwnd);
	static void ShowAboutDialog(HWND mainHwnd);

private:
	static UINT AFX_CDECL UpdateWorkerThread(LPVOID pParam);
};
