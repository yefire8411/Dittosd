#pragma once

class CQuickTapUpdater
{
public:
	static bool IsRunningAsAdmin();
	static bool RestartAsAdmin(HWND mainHwnd);
	static void CheckForUpdatesAsync(HWND mainHwnd);

private:
	static UINT AFX_CDECL UpdateWorkerThread(LPVOID pParam);
};
