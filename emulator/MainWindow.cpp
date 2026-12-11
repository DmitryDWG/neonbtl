/*  This file is part of NEONBTL.
    NEONBTL is free software: you can redistribute it and/or modify it under the terms
of the GNU Lesser General Public License as published by the Free Software Foundation,
either version 3 of the License, or (at your option) any later version.
    NEONBTL is distributed in the hope that it will be useful, but WITHOUT ANY WARRANTY;
without even the implied warranty of MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.
See the GNU Lesser General Public License for more details.
    You should have received a copy of the GNU Lesser General Public License along with
NEONBTL. If not, see <http://www.gnu.org/licenses/>. */

// MainWindow.cpp

#include "stdafx.h"
#include <commdlg.h>
#include <crtdbg.h>
#include <Vfw.h>
#include <CommCtrl.h>

#include "Main.h"
#include "Emulator.h"
#include "Dialogs.h"
#include "Views.h"
#include "ToolWindow.h"

//////////////////////////////////////////////////////////////////////


TCHAR g_szTitle[MAX_LOADSTRING];            // The title bar text
TCHAR g_szWindowClass[MAX_LOADSTRING];      // Main window class name

HWND m_hwndToolbar = NULL;
HWND m_hwndStatusbar = NULL;
HWND m_hwndSplitter = (HWND)INVALID_HANDLE_VALUE;

BOOL m_MainWindow_Fullscreen = FALSE;
LONG m_MainWindow_FullscreenOldStyle = 0;
BOOL m_MainWindow_FullscreenOldMaximized = FALSE;
RECT m_MainWindow_FullscreenOldRect;


//////////////////////////////////////////////////////////////////////
// Forward declarations

void MainWindow_RestorePositionAndShow();
LRESULT CALLBACK MainWindow_WndProc(HWND, UINT, WPARAM, LPARAM);
void MainWindow_AdjustWindowLayout();
bool MainWindow_DoCommand(int commandId);
void MainWindow_DoViewDebug();
//void MainWindow_DoDebugMemoryMap();
void MainWindow_DoDebugDisplayList();
void MainWindow_DoViewToolbar();
void MainWindow_DoViewKeyboard();
void MainWindow_DoViewScreenMode(int newMode);
void MainWindow_DoEmulatorRun();
void MainWindow_DoEmulatorAutostart();
void MainWindow_DoEmulatorReset();
void MainWindow_DoEmulatorSpeed(WORD speed);
void MainWindow_DoEmulatorSound();
void MainWindow_DoEmulatorCovox();
void MainWindow_DoEmulatorMouse();
void MainWindow_DoFileSaveState();
void MainWindow_DoFileLoadState();
void MainWindow_DoEmulatorFloppy(int slot);
void MainWindow_DoEmulatorHardDrive();
void MainWindow_DoEmulatorConf(NeonConfiguration configuration);
void MainWindow_DoEmulatorConfRam(int command);
void MainWindow_DoEmulatorSoundMode(int mode);  // NEONBTL-NG
void MainWindow_DoConfComTcp();  // NEONBTL-NG
void MainWindow_DoConfComPort();  // NEONBTL-NG
void MainWindow_DoConfCardT16();  // NEONBTL-NG
void MainWindow_UpdateSerialStatus();  // NEONBTL-NG
void MainWindow_DoEmulatorConfBkWindow();
void MainWindow_DoEmulatorConfRomFile();
void MainWindow_DoFileScreenshot();
void MainWindow_DoFileRecordVideo(bool dialog);  // NEONBTL-NG: MP4 recording
void MainWindow_DoFileRecordStop();
void MainWindow_DoFileScreenshotToClipboard();
void MainWindow_DoFileScreenshotSaveAs();
void MainWindow_DoFileSettings();
void MainWindow_DoFileSettingsColors();
void MainWindow_OnToolbarGetInfoTip(LPNMTBGETINFOTIP);


//////////////////////////////////////////////////////////////////////


void MainWindow_RegisterClass()
{
    WNDCLASSEX wcex;
    wcex.cbSize = sizeof(WNDCLASSEX);

    wcex.style          = CS_HREDRAW | CS_VREDRAW;
    wcex.lpfnWndProc    = MainWindow_WndProc;
    wcex.cbClsExtra     = 0;
    wcex.cbWndExtra     = 0;
    wcex.hInstance      = g_hInst;
    wcex.hIcon          = LoadIcon(g_hInst, MAKEINTRESOURCE(IDI_APPICON));
    wcex.hCursor        = LoadCursor(NULL, IDC_ARROW);
    wcex.hbrBackground  = (HBRUSH)(COLOR_BTNFACE + 1);
    wcex.lpszMenuName   = MAKEINTRESOURCE(IDC_APPLICATION);
    wcex.lpszClassName  = g_szWindowClass;
    wcex.hIconSm        = LoadIcon(wcex.hInstance, MAKEINTRESOURCE(IDI_SMALL));

    RegisterClassEx(&wcex);

    ToolWindow_RegisterClass();
    OverlappedWindow_RegisterClass();
    SplitterWindow_RegisterClass();

    // Register view classes
    ScreenView_RegisterClass();
    KeyboardView_RegisterClass();
    MemoryView_RegisterClass();
    DebugView_RegisterClasses();
    //MemoryMapView_RegisterClass();
    InstrHistoryView_RegisterClass();
    DisasmView_RegisterClass();
    ConsoleView_RegisterClass();
}

BOOL CreateMainWindow()
{
    // Create the window
    g_hwnd = CreateWindow(
            g_szWindowClass, g_szTitle,
            WS_OVERLAPPED | WS_CAPTION | WS_SYSMENU | WS_THICKFRAME | WS_MAXIMIZEBOX | WS_MINIMIZEBOX | WS_CLIPCHILDREN | WS_CLIPSIBLINGS,
            0, 0, 0, 0,
            NULL, NULL, g_hInst, NULL);
    if (!g_hwnd)
        return FALSE;

    // Create and set up the toolbar and the statusbar
    if (!MainWindow_InitToolbar())
        return FALSE;
    if (!MainWindow_InitStatusbar())
        return FALSE;

    DebugView_Init();
    DisasmView_Init();
    ScreenView_Init();
    KeyboardView_Init();

    // Create screen window as a child of the main window
    ScreenView_Create(g_hwnd, 0, 0);

    MainWindow_RestoreSettings();

    MainWindow_ShowHideToolbar();
    MainWindow_ShowHideKeyboard();
    MainWindow_ShowHideDebug();

    MainWindow_RestorePositionAndShow();

    UpdateWindow(g_hwnd);
    MainWindow_UpdateAllViews();
    MainWindow_UpdateMenu();
    MainWindow_UpdateWindowTitle();

    // Autostart
    if (Settings_GetAutostart())
        ::PostMessage(g_hwnd, WM_COMMAND, ID_EMULATOR_RUN, 0);

    return TRUE;
}

BOOL MainWindow_InitToolbar()
{
    m_hwndToolbar = CreateWindowEx(0, TOOLBARCLASSNAME, NULL,
            WS_CHILD | TBSTYLE_FLAT | TBSTYLE_TRANSPARENT | TBSTYLE_LIST | TBSTYLE_TOOLTIPS | CCS_NOPARENTALIGN | CCS_NODIVIDER,
            4, 4, 0, 0, g_hwnd,
            (HMENU) 102,
            g_hInst, NULL);
    if (!m_hwndToolbar)
        return FALSE;

    SendMessage(m_hwndToolbar, TB_SETEXTENDEDSTYLE, 0, (LPARAM)(DWORD)TBSTYLE_EX_MIXEDBUTTONS);
    SendMessage(m_hwndToolbar, TB_BUTTONSTRUCTSIZE, (WPARAM)sizeof(TBBUTTON), 0);
    SendMessage(m_hwndToolbar, TB_SETBUTTONSIZE, 0, (LPARAM)MAKELONG(26, 26));

    TBADDBITMAP addbitmap;
    addbitmap.hInst = g_hInst;
    addbitmap.nID = IDB_TOOLBAR;
    SendMessage(m_hwndToolbar, TB_ADDBITMAP, 2, (LPARAM)&addbitmap);

    TBBUTTON buttons[11];
    ZeroMemory(buttons, sizeof(buttons));
    for (size_t i = 0; i < sizeof(buttons) / sizeof(TBBUTTON); i++)
    {
        buttons[i].fsState = TBSTATE_ENABLED;
        buttons[i].iString = -1;
    }
    buttons[0].idCommand = ID_EMULATOR_RUN;
    buttons[0].iBitmap = ToolbarImageRun;
    buttons[0].fsStyle = BTNS_BUTTON | BTNS_SHOWTEXT;
    buttons[0].iString = (int)SendMessage(m_hwndToolbar, TB_ADDSTRING, (WPARAM)0, (LPARAM)_T("Run"));
    buttons[1].idCommand = ID_EMULATOR_RESET;
    buttons[1].iBitmap = ToolbarImageReset;
    buttons[1].fsStyle = BTNS_BUTTON | BTNS_SHOWTEXT;
    buttons[1].iString = (int)SendMessage(m_hwndToolbar, TB_ADDSTRING, (WPARAM)0, (LPARAM)_T("Reset"));
    buttons[2].fsStyle = BTNS_SEP;
    buttons[3].idCommand = ID_EMULATOR_FLOPPY0;
    buttons[3].iBitmap = ToolbarImageFloppySlot;
    buttons[3].fsStyle = BTNS_BUTTON | BTNS_SHOWTEXT;
    buttons[3].iString = (int)SendMessage(m_hwndToolbar, TB_ADDSTRING, (WPARAM)0, (LPARAM)_T("0"));
    buttons[4].idCommand = ID_EMULATOR_FLOPPY1;
    buttons[4].iBitmap = ToolbarImageFloppySlot;
    buttons[4].fsStyle = BTNS_BUTTON | BTNS_SHOWTEXT;
    buttons[4].iString = (int)SendMessage(m_hwndToolbar, TB_ADDSTRING, (WPARAM)0, (LPARAM)_T("1"));
    buttons[5].fsStyle = BTNS_SEP;
    buttons[6].idCommand = ID_EMULATOR_HARDDRIVE;
    buttons[6].iBitmap = ToolbarImageHardSlot;
    buttons[6].fsStyle = BTNS_BUTTON | BTNS_SHOWTEXT;
    buttons[6].iString = (int)SendMessage(m_hwndToolbar, TB_ADDSTRING, (WPARAM)0, (LPARAM)_T("IDE"));
    buttons[7].fsStyle = BTNS_SEP;
    buttons[8].idCommand = ID_EMULATOR_SOUND;
    buttons[8].iBitmap = 8;
    buttons[8].fsStyle = BTNS_BUTTON | BTNS_SHOWTEXT;
    buttons[9].idCommand = ID_FILE_SCREENSHOT;
    buttons[9].iBitmap = ToolbarImageScreenshot;
    buttons[9].fsStyle = BTNS_BUTTON;
    buttons[10].idCommand = ID_FILE_RECORDQUICK;  // NEONBTL-NG: start video recording with the default name / stop (as F9)
    buttons[10].iBitmap = ToolbarImageRecord;
    buttons[10].fsStyle = BTNS_BUTTON;

    SendMessage(m_hwndToolbar, TB_ADDBUTTONS, (WPARAM) sizeof(buttons) / sizeof(TBBUTTON), (LPARAM) &buttons);

    if (Settings_GetToolbar())
        ShowWindow(m_hwndToolbar, SW_SHOW);

    return TRUE;
}

BOOL MainWindow_InitStatusbar()
{
    TCHAR welcomeTemplate[100];
    LoadString(g_hInst, IDS_WELCOME, welcomeTemplate, 100);
    TCHAR buffer[100];
    wsprintf(buffer, welcomeTemplate, _T(NEONBTL_VERSION_STRING));
    m_hwndStatusbar = CreateStatusWindow(
            WS_CHILD | WS_VISIBLE | SBT_TOOLTIPS | CCS_NOPARENTALIGN | CCS_NODIVIDER,
            buffer,
            g_hwnd, 101);
    if (!m_hwndStatusbar)
        return FALSE;

    int statusbarParts[7] = {280, 325, 395, 465, 605, 785, -1};
    SendMessage(m_hwndStatusbar, SB_SETPARTS, sizeof(statusbarParts) / sizeof(int), (LPARAM) statusbarParts);

    return TRUE;
}

void MainWindow_RestoreSettings()
{
    TCHAR buf[MAX_PATH];

    // Reattach floppy images
    for (int slot = 0; slot < 2; slot++)
    {
        buf[0] = _T('\0');
        Settings_GetFloppyFilePath(slot, buf);
        if (buf[0] != _T('\0'))
        {
            if (! g_pBoard->AttachFloppyImage(slot, buf))
                Settings_SetFloppyFilePath(slot, NULL);
        }
    }

    Settings_GetHardFilePath(buf);
    if (buf[0] != _T('\0'))
    {
        if (!g_pBoard->AttachHardImage(buf))
            Settings_SetHardFilePath(NULL);
    }

    // Restore ScreenViewMode
    int scrmode = Settings_GetScreenViewMode();
    ScreenView_SetScreenMode(scrmode);
}

void MainWindow_SavePosition()
{
    WINDOWPLACEMENT placement;
    placement.length = sizeof(WINDOWPLACEMENT);
    ::GetWindowPlacement(g_hwnd, &placement);

    Settings_SetWindowRect(&(placement.rcNormalPosition));
    Settings_SetWindowMaximized(placement.showCmd == SW_SHOWMAXIMIZED);
}
void MainWindow_RestorePositionAndShow()
{
    RECT rc;
    if (!Settings_GetWindowRect(&rc))
    {
        rc.left = rc.top = 0;
        rc.right = 900;  rc.bottom = 720;
    }

    HMONITOR hmonitor = ::MonitorFromRect(&rc, MONITOR_DEFAULTTONULL);
    if (hmonitor == NULL)
    {
        hmonitor = ::MonitorFromRect(&rc, MONITOR_DEFAULTTOPRIMARY);
        MONITORINFO info;
        ::GetMonitorInfo(hmonitor, &info);
        rc = info.rcMonitor;
    }

    ::SetWindowPos(g_hwnd, NULL, rc.left, rc.top, rc.right - rc.left, rc.bottom - rc.top,
            SWP_NOACTIVATE | SWP_NOZORDER);

    ::ShowWindow(g_hwnd, Settings_GetWindowMaximized() ? SW_SHOWMAXIMIZED : SW_SHOW);
}

void MainWindow_UpdateWindowTitle()
{
    LPCTSTR emustate = g_okEmulatorRunning ? _T("run") : _T("stop");
    int memsize = NeonConfRamKb(g_pBoard->GetConfiguration());
    TCHAR buffer[100];
    wsprintf(buffer, _T("%s%s - %d KB - [%s]"), g_szTitle,
             g_pBoard->IsBkWindow() ? _T(" [BK]") : _T(""), memsize, emustate);
    SetWindowText(g_hwnd, buffer);
}

// Processes messages for the main window
LRESULT CALLBACK MainWindow_WndProc(HWND hWnd, UINT message, WPARAM wParam, LPARAM lParam)
{
    switch (message)
    {
    case WM_ACTIVATE:
        SetFocus(g_hwndScreen);
        break;
    case WM_COMMAND:
        {
            int wmId = LOWORD(wParam);
            //int wmEvent = HIWORD(wParam);
            bool okProcessed = MainWindow_DoCommand(wmId);
            if (!okProcessed)
                return DefWindowProc(hWnd, message, wParam, lParam);
        }
        break;
    case WM_DESTROY:
        MainWindow_SavePosition();
        PostQuitMessage(0);
        break;
    case WM_SIZE:
        MainWindow_AdjustWindowLayout();
        break;
    case WM_NOTIFY:
        {
            //int idCtrl = (int) wParam;
            HWND hwndFrom = ((LPNMHDR) lParam)->hwndFrom;
            UINT code = ((LPNMHDR) lParam)->code;
            if (code == TTN_SHOW)
            {
                return 0;
            }
            else if (hwndFrom == m_hwndToolbar && code == TBN_GETINFOTIP)
            {
                MainWindow_OnToolbarGetInfoTip((LPNMTBGETINFOTIP) lParam);
            }
            else
                return DefWindowProc(hWnd, message, wParam, lParam);
        }
        break;
    default:
        return DefWindowProc(hWnd, message, wParam, lParam);
    }
    return 0;
}

void MainWindow_AdjustWindowSize()
{
    const int MAX_DEBUG_WIDTH = 1450;
    const int MAX_DEBUG_HEIGHT = 1400;

    WINDOWPLACEMENT placement;
    placement.length = sizeof(WINDOWPLACEMENT);
    ::GetWindowPlacement(g_hwnd, &placement);
    if (placement.showCmd == SW_MAXIMIZE)
        return;

    // Get metrics
    RECT rcWorkArea;  SystemParametersInfo(SPI_GETWORKAREA, 0, &rcWorkArea, 0);
    int cxFrame   = ::GetSystemMetrics(SM_CXDLGFRAME);
    int cyFrame   = ::GetSystemMetrics(SM_CYDLGFRAME);
    int cyCaption = ::GetSystemMetrics(SM_CYCAPTION);
    int cyMenu    = ::GetSystemMetrics(SM_CYMENU);

    RECT rcToolbar;  GetWindowRect(m_hwndToolbar, &rcToolbar);
    int cyToolbar = rcToolbar.bottom - rcToolbar.top;
    RECT rcScreen;  GetWindowRect(g_hwndScreen, &rcScreen);
    int cxScreen = rcScreen.right - rcScreen.left;
    int cyScreen = rcScreen.bottom - rcScreen.top;
    RECT rcStatus;  GetWindowRect(m_hwndStatusbar, &rcStatus);
    int cyStatus = rcStatus.bottom - rcStatus.top;
    int cyKeyboard = 0;

    if (Settings_GetKeyboard())
    {
        RECT rcKeyboard;  GetWindowRect(g_hwndKeyboard, &rcKeyboard);
        cyKeyboard = rcKeyboard.bottom - rcKeyboard.top;
    }

    // Adjust main window size
    int xLeft = rcWorkArea.left;
    int yTop = rcWorkArea.top;
    int cxWidth, cyHeight;
    if (Settings_GetDebug())
    {
        cxWidth = rcWorkArea.right - rcWorkArea.left;
        if (cxWidth > MAX_DEBUG_WIDTH) cxWidth = MAX_DEBUG_WIDTH;
        cyHeight = rcWorkArea.bottom - rcWorkArea.top;
        if (cyHeight > MAX_DEBUG_HEIGHT) cyHeight = MAX_DEBUG_HEIGHT;
    }
    else
    {
        cxWidth = cxScreen + cxFrame * 2 + 8;
        cyHeight = cyCaption + cyMenu + cyScreen + 4 + cyStatus + cyFrame * 2;
        if (Settings_GetToolbar())
            cyHeight += cyToolbar;
        if (Settings_GetKeyboard())
            cyHeight += cyKeyboard;
    }

    SetWindowPos(g_hwnd, NULL, xLeft, yTop, cxWidth, cyHeight, SWP_NOZORDER);
}

void MainWindow_AdjustWindowLayout()
{
    RECT rcStatus;  GetWindowRect(m_hwndStatusbar, &rcStatus);
    int cyStatus = rcStatus.bottom - rcStatus.top;

    int yScreen = 0;
    int cxScreen = 0, cyScreen = 0;

    int cyToolbar = 0;
    if (Settings_GetToolbar())
    {
        RECT rcToolbar;  GetWindowRect(m_hwndToolbar, &rcToolbar);
        cyToolbar = rcToolbar.bottom - rcToolbar.top;
        yScreen += cyToolbar + 4;
    }

    RECT rc;  GetClientRect(g_hwnd, &rc);

    if (!Settings_GetDebug())  // No debug views -- keyboard snapped to bottom
    {
        cxScreen = rc.right;

        int yTape = rc.bottom - cyStatus + 4;

        int yKeyboard = yTape;
        int cxKeyboard = 0, cyKeyboard = 0;
        if (Settings_GetKeyboard())  // Snapped to bottom
        {
            RECT rcKeyboard;  GetWindowRect(g_hwndKeyboard, &rcKeyboard);
            cxKeyboard = rcKeyboard.right - rcKeyboard.left;
            cyKeyboard = rcKeyboard.bottom - rcKeyboard.top;
            yKeyboard = yTape - cyKeyboard - 4;
        }

        cyScreen = yKeyboard - yScreen - 4;
        if (cyScreen < NEON_SCREEN_HEIGHT) cyScreen = NEON_SCREEN_HEIGHT;

        if (Settings_GetKeyboard())
        {
            int xKeyboard = (cxScreen - cxKeyboard) / 2;
            SetWindowPos(g_hwndKeyboard, NULL, xKeyboard, yKeyboard, 0, 0, SWP_NOZORDER | SWP_NOSIZE | SWP_NOCOPYBITS);
        }
    }
    if (Settings_GetDebug())  // Debug views shown -- keyboard snapped to top
    {
        cxScreen = 660;
        cyScreen = NEON_SCREEN_HEIGHT + 8;

        int yKeyboard = yScreen + cyScreen + 4;
        int yTape = yKeyboard;
        int yConsole = yTape;

        if (Settings_GetKeyboard())
        {
            RECT rcKeyboard;  GetWindowRect(g_hwndKeyboard, &rcKeyboard);
            int cxKeyboard = rcKeyboard.right - rcKeyboard.left;
            int cyKeyboard = rcKeyboard.bottom - rcKeyboard.top;
            int xKeyboard = (cxScreen - cxKeyboard) / 2;
            SetWindowPos(g_hwndKeyboard, NULL, xKeyboard, yKeyboard, 0, 0, SWP_NOZORDER | SWP_NOSIZE | SWP_NOCOPYBITS);
            yTape += cyKeyboard + 4;
            yConsole += cyKeyboard + 4;
        }

        int cyConsole = rc.bottom - cyStatus - yConsole - 4;
        SetWindowPos(g_hwndConsole, NULL, 0, yConsole, cxScreen, cyConsole, SWP_NOZORDER);

        RECT rcDebug;  GetWindowRect(g_hwndDebug, &rcDebug);
        int cxDebug = rc.right - cxScreen - 4;
        int cyDebug = rcDebug.bottom - rcDebug.top;
        SetWindowPos(g_hwndDebug, NULL, cxScreen + 4, 0, cxDebug, cyDebug, SWP_NOZORDER);

        RECT rcDisasm;  GetWindowRect(g_hwndDisasm, &rcDisasm);
        int yDebug = cyDebug + 4;
        int cyDisasm = rcDisasm.bottom - rcDisasm.top;

        // Row of views, left to right: Disasm, Instr History (if shown)
        bool okHistory = Settings_GetInstrHistory() && g_hwndInstrHistory != INVALID_HANDLE_VALUE;
        int cxDisasm = cxDebug;
        if (okHistory)
            cxDisasm = min(DisasmView_GetWidth(), cxDebug);  // With History shown to the right, Disasm has limited width
        SetWindowPos(g_hwndDisasm, NULL, cxScreen + 4, yDebug, cxDisasm, cyDisasm, SWP_NOZORDER);
        if (okHistory)
        {
            int cxRowLeft = cxDebug - cxDisasm - 4;
            int cxHistory = min(InstrHistoryView_GetWidth(), cxRowLeft);
            if (cxHistory < 0) cxHistory = 0;
            SetWindowPos(g_hwndInstrHistory, NULL, cxScreen + 4 + cxDisasm + 4, yDebug, cxHistory, cyDisasm, SWP_NOZORDER);
        }

        int yMemory = cyDebug + 4 + cyDisasm + 4;
        int cyMemory = rc.bottom - yMemory;
        SetWindowPos(g_hwndMemory, NULL, cxScreen + 4, yMemory, cxDebug, cyMemory, SWP_NOZORDER);

        SetWindowPos(m_hwndSplitter, NULL, cxScreen + 4, yMemory - 4, cxDebug, 4, SWP_NOZORDER);
    }

    SetWindowPos(m_hwndToolbar, NULL, 4, 4, cxScreen, cyToolbar, SWP_NOZORDER);

    SetWindowPos(g_hwndScreen, NULL, 0, yScreen, cxScreen, cyScreen, SWP_NOZORDER);

    int cyStatusReal = rcStatus.bottom - rcStatus.top;
    SetWindowPos(m_hwndStatusbar, NULL, 0, rc.bottom - cyStatusReal, cxScreen, cyStatusReal, SWP_NOZORDER | SWP_SHOWWINDOW);
}

void MainWindow_ShowHideDebug()
{
    if (!Settings_GetDebug())
    {
        // Delete debug views
        if (m_hwndSplitter != INVALID_HANDLE_VALUE)
            DestroyWindow(m_hwndSplitter);
        if (g_hwndConsole != INVALID_HANDLE_VALUE)
            DestroyWindow(g_hwndConsole);
        if (g_hwndDebug != INVALID_HANDLE_VALUE)
            DestroyWindow(g_hwndDebug);
        if (g_hwndDisasm != INVALID_HANDLE_VALUE)
            DestroyWindow(g_hwndDisasm);
        if (g_hwndInstrHistory != INVALID_HANDLE_VALUE)
            DestroyWindow(g_hwndInstrHistory);
        if (g_hwndMemory != INVALID_HANDLE_VALUE)
            DestroyWindow(g_hwndMemory);
        //if (g_hwndMemoryMap != INVALID_HANDLE_VALUE)
        //    DestroyWindow(g_hwndMemoryMap);

        MainWindow_AdjustWindowSize();
    }
    else  // Debug Views ON
    {
        MainWindow_AdjustWindowSize();

        // Calculate children positions
        RECT rc;  GetClientRect(g_hwnd, &rc);
        RECT rcScreen;  GetWindowRect(g_hwndScreen, &rcScreen);
        RECT rcStatus;  GetWindowRect(m_hwndStatusbar, &rcStatus);
        int cyStatus = rcStatus.bottom - rcStatus.top;
        int yConsoleTop = rcScreen.bottom - rcScreen.top + 8;
        int cxConsoleWidth = rcScreen.right - rcScreen.left;
        int cyConsoleHeight = rc.bottom - cyStatus - yConsoleTop - 4;
        int xDebugLeft = (rcScreen.right - rcScreen.left) + 8;
        int cxDebugWidth = rc.right - xDebugLeft - 4;
        int cyDebugHeight = 218;
        int yDisasmTop = 4 + cyDebugHeight + 4;
        int cyDisasmHeight = 306;
        int yMemoryTop = cyDebugHeight + 4 + cyDisasmHeight + 8;
        int cyMemoryHeight = rc.bottom - cyStatus - yMemoryTop - 4;

        // Create debug views
        if (g_hwndConsole == INVALID_HANDLE_VALUE)
            ConsoleView_Create(g_hwnd, 4, yConsoleTop, cxConsoleWidth, cyConsoleHeight);
        if (g_hwndDebug == INVALID_HANDLE_VALUE)
            DebugView_Create(g_hwnd, xDebugLeft, 4, cxDebugWidth, cyDebugHeight);
        if (g_hwndDisasm == INVALID_HANDLE_VALUE)
            DisasmView_Create(g_hwnd, xDebugLeft, yDisasmTop, cxDebugWidth, cyDisasmHeight);
        if (g_hwndInstrHistory == INVALID_HANDLE_VALUE && Settings_GetInstrHistory())
            InstrHistoryView_Create(g_hwnd, xDebugLeft, yDisasmTop, cxDebugWidth, cyDisasmHeight);
        if (g_hwndMemory == INVALID_HANDLE_VALUE)
            MemoryView_Create(g_hwnd, xDebugLeft, yMemoryTop, cxDebugWidth, cyMemoryHeight);
        m_hwndSplitter = SplitterWindow_Create(g_hwnd, g_hwndDisasm, g_hwndMemory);
    }

    MainWindow_AdjustWindowLayout();

    MainWindow_UpdateMenu();

    SetFocus(g_hwndScreen);
}

void MainWindow_ShowHideToolbar()
{
    ShowWindow(m_hwndToolbar, Settings_GetToolbar() ? SW_SHOW : SW_HIDE);

    MainWindow_AdjustWindowSize();
    MainWindow_AdjustWindowLayout();
    MainWindow_UpdateMenu();
}

void MainWindow_ShowHideKeyboard()
{
    if (!Settings_GetKeyboard())
    {
        if (g_hwndKeyboard != INVALID_HANDLE_VALUE)
        {
            ::DestroyWindow(g_hwndKeyboard);
            g_hwndKeyboard = (HWND)INVALID_HANDLE_VALUE;
        }
    }
    else
    {
        // Calculate children positions
        RECT rc;  GetClientRect(g_hwnd, &rc);
        RECT rcScreen;  GetWindowRect(g_hwndScreen, &rcScreen);
        int yKeyboardTop = rcScreen.bottom - rcScreen.top + 8;
        int cxKeyboardWidth = rcScreen.right - rcScreen.left;
        cxKeyboardWidth = max(cxKeyboardWidth, 580);
        int cyKeyboardHeight = 200;

        if (g_hwndKeyboard == INVALID_HANDLE_VALUE)
            KeyboardView_Create(g_hwnd, 4, yKeyboardTop, cxKeyboardWidth, cyKeyboardHeight);
    }

    MainWindow_AdjustWindowSize();
    MainWindow_AdjustWindowLayout();
    MainWindow_UpdateMenu();
}

void MainWindow_ShowHideInstrHistory()
{
    if (!Settings_GetInstrHistory())
    {
        if (g_hwndInstrHistory != INVALID_HANDLE_VALUE)
        {
            ::DestroyWindow(g_hwndInstrHistory);
            g_hwndInstrHistory = (HWND)INVALID_HANDLE_VALUE;
        }
    }
    else if (Settings_GetDebug())
    {
        // The position and size will be set by MainWindow_AdjustWindowLayout()
        if (g_hwndInstrHistory == INVALID_HANDLE_VALUE)
            InstrHistoryView_Create(g_hwnd, 0, 0, 0, 0);
    }

    MainWindow_AdjustWindowLayout();
    MainWindow_UpdateMenu();
}

void MainWindow_ShowHideDisplayListViewer()
{
    if (g_hwndDisplayList == INVALID_HANDLE_VALUE)
    {
        RECT rcScreen;  ::GetWindowRect(g_hwndScreen, &rcScreen);
        int x = 600;
        int y = rcScreen.top - 4 - ::GetSystemMetrics(SM_CYSMCAPTION);
        DisplayListView_Create(x, y);
    }
    else
    {
        ::SetFocus(g_hwndDisplayList);
    }
}

void MainWindow_UpdateMenu()
{
    // Get main menu
    HMENU hMenu = GetMenu(g_hwnd);

    // Emulator|Run check
    CheckMenuItem(hMenu, ID_EMULATOR_RUN, (g_okEmulatorRunning ? MF_CHECKED : MF_UNCHECKED));
    SendMessage(m_hwndToolbar, TB_CHECKBUTTON, ID_EMULATOR_RUN, (g_okEmulatorRunning ? 1 : 0));
    //MainWindow_SetToolbarImage(ID_EMULATOR_RUN, g_okEmulatorRunning ? ToolbarImageRun : ToolbarImagePause);
    // View|Debug check
    CheckMenuItem(hMenu, ID_VIEW_TOOLBAR, (Settings_GetToolbar() ? MF_CHECKED : MF_UNCHECKED));
    CheckMenuItem(hMenu, ID_VIEW_KEYBOARD, (Settings_GetKeyboard() ? MF_CHECKED : MF_UNCHECKED));
    // View|Screen Mode
    UINT scrmodecmd = 0;
    switch (ScreenView_GetScreenMode())
    {
    case 0: scrmodecmd = ID_VIEW_SCREENMODE0; break;
    case 1: scrmodecmd = ID_VIEW_SCREENMODE1; break;
    case 2: scrmodecmd = ID_VIEW_SCREENMODE2; break;
    case 3: scrmodecmd = ID_VIEW_SCREENMODE3; break;
    case 4: scrmodecmd = ID_VIEW_SCREENMODE4; break;
    case 5: scrmodecmd = ID_VIEW_SCREENMODE5; break;
    case 6: scrmodecmd = ID_VIEW_SCREENMODE6; break;
    }
    CheckMenuRadioItem(hMenu, ID_VIEW_SCREENMODE0, ID_VIEW_SCREENMODE6, scrmodecmd, MF_BYCOMMAND);

    // Emulator menu options
    CheckMenuItem(hMenu, ID_EMULATOR_AUTOSTART, (Settings_GetAutostart() ? MF_CHECKED : MF_UNCHECKED));
    CheckMenuItem(hMenu, ID_EMULATOR_SOUND, (Settings_GetSound() ? MF_CHECKED : MF_UNCHECKED));
    CheckMenuItem(hMenu, ID_EMULATOR_COVOX, (Settings_GetSoundCovox() ? MF_CHECKED : MF_UNCHECKED));
    // NEONBTL-NG: sound output mode, serial TCP console
    {
        UINT soundcmd = ID_EMULATOR_SOUND_MONO;
        if (Settings_GetSoundMode() == NEON_SOUND_STEREO_RDC) soundcmd = ID_EMULATOR_SOUND_STEREO;
        CheckMenuRadioItem(hMenu, ID_EMULATOR_SOUND_MONO, ID_EMULATOR_SOUND_STEREO, soundcmd, MF_BYCOMMAND);
        CheckMenuItem(hMenu, ID_CONF_COM_TCP, (Settings_GetSerialTcp() ? MF_CHECKED : MF_UNCHECKED));
        CheckMenuItem(hMenu, ID_CONF_CARD_T16, (Settings_GetCardT16() ? MF_CHECKED : MF_UNCHECKED));  // NEONBTL-NG ARGON
        MainWindow_UpdateSerialStatus();
    }
    CheckMenuItem(hMenu, ID_EMULATOR_MOUSE, (Settings_GetMouse() ? MF_CHECKED : MF_UNCHECKED));
    // NEONBTL-NG: video recording
    EnableMenuItem(hMenu, ID_FILE_RECORDVIDEO, Emulator_IsRecording() ? MF_GRAYED : MF_ENABLED);
    EnableMenuItem(hMenu, ID_FILE_RECORDQUICK, Emulator_IsRecording() ? MF_GRAYED : MF_ENABLED);
    EnableMenuItem(hMenu, ID_FILE_RECORDSTOP, Emulator_IsRecording() ? MF_ENABLED : MF_GRAYED);
    MainWindow_SetToolbarImage(ID_FILE_RECORDQUICK, Emulator_IsRecording() ? ToolbarImageRecordStop : ToolbarImageRecord);
    SendMessage(m_hwndToolbar, TB_CHECKBUTTON, ID_FILE_RECORDQUICK, (Emulator_IsRecording() ? 1 : 0));

    MainWindow_SetToolbarImage(ID_EMULATOR_SOUND, (Settings_GetSound() ? ToolbarImageSoundOn : ToolbarImageSoundOff));
    EnableMenuItem(hMenu, ID_DEBUG_STEPINTO, (g_okEmulatorRunning ? MF_DISABLED : MF_ENABLED));

    UINT speedcmd = 0;
    switch (Settings_GetRealSpeed())
    {
    case 0x7ffd: speedcmd = ID_EMULATOR_SPEED10;   break;
    case 0x7ffe: speedcmd = ID_EMULATOR_SPEED25;   break;
    case 0x7fff: speedcmd = ID_EMULATOR_SPEED50;   break;
    case 0:      speedcmd = ID_EMULATOR_SPEEDMAX;  break;
    case 1:      speedcmd = ID_EMULATOR_REALSPEED; break;
    case 2:      speedcmd = ID_EMULATOR_SPEED200;  break;
    case 3:      speedcmd = ID_EMULATOR_SPEED400;  break;
    }
    CheckMenuRadioItem(hMenu, ID_EMULATOR_SPEED10, ID_EMULATOR_SPEED400, speedcmd, MF_BYCOMMAND);

    UINT ramcmd = ID_CONF_RAM512;
    switch (NeonConfRamKb(Settings_GetConfiguration()))
    {
    case 512:  ramcmd = ID_CONF_RAM512;  break;
    case 1024: ramcmd = ID_CONF_RAM1024; break;
    case 2048: ramcmd = ID_CONF_RAM2048; break;
    case 4096: ramcmd = ID_CONF_RAM4096; break;
    case 2560:
        ramcmd = ((Settings_GetConfiguration() >> 4) & 3) == 2 ? ID_CONF_RAM2048N512 : ID_CONF_RAM512N2048;
        break;
    }
    CheckMenuRadioItem(hMenu, ID_CONF_RAM512, ID_CONF_RAM4096, ramcmd, MF_BYCOMMAND);

    CheckMenuItem(hMenu, ID_CONF_BKWIN, (Settings_GetConfiguration() & NEON_COPT_BKWIN) ? MF_CHECKED : MF_UNCHECKED);

}

// Process menu command
// Returns: true - command was processed, false - command not found
bool MainWindow_DoCommand(int commandId)
{
    switch (commandId)
    {
    case ID_FILE_LOADSTATE:
        MainWindow_DoFileLoadState();
        break;
    case ID_FILE_SAVESTATE:
        MainWindow_DoFileSaveState();
        break;
    case ID_FILE_SCREENSHOT:
        MainWindow_DoFileScreenshot();
        break;
    case ID_FILE_SCREENSHOTTOCLIPBOARD:
        MainWindow_DoFileScreenshotToClipboard();
        break;
    case ID_FILE_SAVESCREENSHOTAS:
        MainWindow_DoFileScreenshotSaveAs();
        break;
    case ID_FILE_RECORDVIDEO:  // NEONBTL-NG
        MainWindow_DoFileRecordVideo(true);
        break;
    case ID_FILE_RECORDQUICK:  // F9: start with the default name / stop
        {
            static DWORD dwLastToggle = 0;  // a held F9 repeats WM_KEYDOWN: one toggle per 0.7 s
            DWORD dwNow = ::GetTickCount();
            if (dwLastToggle != 0 && dwNow - dwLastToggle < 700)
                break;
            dwLastToggle = dwNow;
            if (Emulator_IsRecording())
                MainWindow_DoFileRecordStop();
            else
                MainWindow_DoFileRecordVideo(false);
        }
        break;
    case ID_FILE_RECORDSTOP:
        MainWindow_DoFileRecordStop();
        break;
    case ID_FILE_SETTINGS:
        MainWindow_DoFileSettings();
        break;
    case ID_FILE_SETTINGS_COLORS:
        MainWindow_DoFileSettingsColors();
        break;
    case IDM_EXIT:
        DestroyWindow(g_hwnd);
        break;
    case ID_VIEW_TOOLBAR:
        MainWindow_DoViewToolbar();
        break;
    case ID_VIEW_KEYBOARD:
        MainWindow_DoViewKeyboard();
        break;
    case ID_VIEW_SCREENMODE0:
        MainWindow_DoViewScreenMode(0);
        break;
    case ID_VIEW_SCREENMODE1:
        MainWindow_DoViewScreenMode(1);
        break;
    case ID_VIEW_SCREENMODE2:
        MainWindow_DoViewScreenMode(2);
        break;
    case ID_VIEW_SCREENMODE3:
        MainWindow_DoViewScreenMode(3);
        break;
    case ID_VIEW_SCREENMODE4:
        MainWindow_DoViewScreenMode(4);
        break;
    case ID_VIEW_SCREENMODE5:
        MainWindow_DoViewScreenMode(5);
        break;
    case ID_VIEW_SCREENMODE6:
        MainWindow_DoViewScreenMode(6);
        break;
    case ID_EMULATOR_RUN:
        MainWindow_DoEmulatorRun();
        break;
    case ID_EMULATOR_RESET:
        MainWindow_DoEmulatorReset();
        break;
    case ID_EMULATOR_AUTOSTART:
        MainWindow_DoEmulatorAutostart();
        break;
    case ID_EMULATOR_SOUND:
        MainWindow_DoEmulatorSound();
        break;
    case ID_EMULATOR_COVOX:
        MainWindow_DoEmulatorCovox();
        break;
    case ID_EMULATOR_SOUND_MONO:  // NEONBTL-NG
        MainWindow_DoEmulatorSoundMode(NEON_SOUND_MONO_SPEAKER);
        break;
    case ID_EMULATOR_SOUND_STEREO:
        MainWindow_DoEmulatorSoundMode(NEON_SOUND_STEREO_RDC);
        break;
    case ID_CONF_COM_TCP:
        MainWindow_DoConfComTcp();
        break;
    case ID_CONF_COM_PORT:
        MainWindow_DoConfComPort();
        break;
    case ID_CONF_CARD_T16:
        MainWindow_DoConfCardT16();
        break;
    case ID_CONF_RAM512:
    case ID_CONF_RAM1024:
    case ID_CONF_RAM2048:
    case ID_CONF_RAM512N2048:
    case ID_CONF_RAM2048N512:
    case ID_CONF_RAM4096:
        MainWindow_DoEmulatorConfRam(commandId);
        break;
    case ID_CONF_BKWIN:
        MainWindow_DoEmulatorConfBkWindow();
        break;
    case ID_CONF_ROMFILE:
        MainWindow_DoEmulatorConfRomFile();
        break;
    case ID_EMULATOR_MOUSE:
        MainWindow_DoEmulatorMouse();
        break;
    case ID_EMULATOR_SPEED10:
        MainWindow_DoEmulatorSpeed(0x7ffd);
        break;
    case ID_EMULATOR_SPEED25:
        MainWindow_DoEmulatorSpeed(0x7ffe);
        break;
    case ID_EMULATOR_SPEED50:
        MainWindow_DoEmulatorSpeed(0x7fff);
        break;
    case ID_EMULATOR_SPEEDMAX:
        MainWindow_DoEmulatorSpeed(0);
        break;
    case ID_EMULATOR_REALSPEED:
        MainWindow_DoEmulatorSpeed(1);
        break;
    case ID_EMULATOR_SPEED200:
        MainWindow_DoEmulatorSpeed(2);
        break;
    case ID_EMULATOR_SPEED400:
        MainWindow_DoEmulatorSpeed(3);
        break;
    case ID_EMULATOR_FLOPPY0:
        MainWindow_DoEmulatorFloppy(0);
        break;
    case ID_EMULATOR_FLOPPY1:
        MainWindow_DoEmulatorFloppy(1);
        break;
    case ID_EMULATOR_HARDDRIVE:
        MainWindow_DoEmulatorHardDrive();
        break;
    case ID_VIEW_DEBUG:
        MainWindow_DoViewDebug();
        break;
    case ID_VIEW_INSTRHISTORY:
        if (Settings_GetDebug())
        {
            Settings_SetInstrHistory(!Settings_GetInstrHistory());
            MainWindow_ShowHideInstrHistory();
        }
        break;
    case ID_VIEW_DISPLAY_LIST:
        MainWindow_DoDebugDisplayList();
        break;
    case ID_DEBUG_STEPINTO:
        if (!g_okEmulatorRunning && Settings_GetDebug())
            ConsoleView_StepInto();
        break;
    case ID_DEBUG_STEPOVER:
        if (!g_okEmulatorRunning && Settings_GetDebug())
            ConsoleView_StepOver();
        break;
    case ID_DEBUG_CLEARCONSOLE:
        if (Settings_GetDebug())
            ConsoleView_ClearConsole();
        break;
    case ID_DEBUG_DELETEALLBREAKPTS:
        if (Settings_GetDebug())
            ConsoleView_DeleteAllBreakpoints();
        break;
    case ID_DEBUG_SUBTITLES:
        DisasmView_LoadUnloadSubtitles();
        break;
    case ID_DEBUG_MEMORY_CPU:
    case ID_DEBUG_MEMORY_HALT:
    case ID_DEBUG_MEMORY_USER:
        MemoryView_SetViewMode((MemoryViewMode)(commandId - ID_DEBUG_MEMORY_CPU));
        break;
    case ID_DEBUG_MEMORY_WORDBYTE:
        MemoryView_SwitchWordByte();
        break;
    case ID_DEBUG_MEMORY_GOTO:
        MemoryView_SelectAddress();
        break;
    case IDM_ABOUT:
        ShowAboutBox();
        break;
    case ID_HELP_COMMAND_LINE_HELP:
        ShowCommandLineHelpBox();
        break;
    default:
        return false;
    }
    return true;
}

void MainWindow_DoViewDebug()
{
    MainWindow_DoViewScreenMode(0);  // Switch to Normal Height mode

    Settings_SetDebug(!Settings_GetDebug());
    MainWindow_ShowHideDebug();
}
void MainWindow_DoViewToolbar()
{
    Settings_SetToolbar(!Settings_GetToolbar());
    MainWindow_ShowHideToolbar();
}
void MainWindow_DoViewKeyboard()
{
    Settings_SetKeyboard(!Settings_GetKeyboard());
    MainWindow_ShowHideKeyboard();
}
void MainWindow_DoDebugDisplayList()
{
    MainWindow_ShowHideDisplayListViewer();
}

void MainWindow_DoViewScreenMode(int newMode)
{
    if (Settings_GetDebug() && newMode > 0) return;  // Deny switching in Debug mode

    ScreenView_SetScreenMode(newMode);

    MainWindow_AdjustWindowSize();
    MainWindow_AdjustWindowLayout();
    MainWindow_UpdateMenu();

    Settings_SetScreenViewMode(newMode);
}

void MainWindow_DoEmulatorRun()
{
    if (g_okEmulatorRunning)
    {
        Emulator_Stop();

        if (g_nFaststartFrames > 0)
            Main_CancelFastStart();
    }
    else
    {
        Emulator_Start();
    }
}
void MainWindow_DoEmulatorAutostart()
{
    Settings_SetAutostart(!Settings_GetAutostart());

    MainWindow_UpdateMenu();
}
void MainWindow_DoEmulatorReset()
{
    Emulator_Reset();
}
void MainWindow_DoEmulatorSpeed(WORD speed)
{
    g_nFaststartFrames = 0;

    Settings_SetRealSpeed(speed);
    Emulator_SetSpeed(speed);

    MainWindow_UpdateMenu();
}

void MainWindow_DoEmulatorSound()
{
    Settings_SetSound(!Settings_GetSound());

    Emulator_SetSound(Settings_GetSound() != 0);

    MainWindow_UpdateMenu();
}
void MainWindow_DoEmulatorCovox()
{
    Settings_SetSoundCovox(!Settings_GetSoundCovox());

    Emulator_SetCovox(Settings_GetSoundCovox() != 0);

    MainWindow_UpdateMenu();
}

// NEONBTL-NG: sound output mode (SoundBoard.cpp): original speaker / RDC stereo = NG XP4 / NG speaker; no machine reset needed
void MainWindow_DoEmulatorSoundMode(int mode)
{
    Settings_SetSoundMode((WORD)mode);
    Emulator_SetSoundMode(mode);
    MainWindow_UpdateMenu();
}

// NEONBTL-NG: TCP console of the serial port on 127.0.0.1 (no machine reset needed)
void MainWindow_UpdateSerialStatus()
{
    TCHAR buf[96];
    Emulator_GetSerialTcpStatus(buf, 96);
    MainWindow_SetStatusbarText(StatusbarPartSerial, buf);
}
void MainWindow_DoConfComTcp()
{
    BOOL on = !Settings_GetSerialTcp();
    Settings_SetSerialTcp(on);
    if (!Emulator_SetSerialTcp(on != 0, Settings_GetSerialTcpPort()))
    {
        TCHAR msg[160];
        _sntprintf(msg, 159, _T("Не удалось открыть порт TCP 127.0.0.1:%u (занят другой программой?). Выберите другой: Configuration > COM: порт TCP."),
                (unsigned)Settings_GetSerialTcpPort());
        msg[159] = 0;
        AlertWarning(msg);
    }
    MainWindow_UpdateMenu();
}
// NEONBTL-NG ARGON: slot card YM2149F + virtual modem on/off (like plugging the card in: takes effect at once)
void MainWindow_DoConfCardT16()
{
    BOOL on = !Settings_GetCardT16();
    Settings_SetCardT16(on);
    Emulator_SetCardT16(on != 0);
    TCHAR buf[120];
    Emulator_GetCardT16Status(buf, 120);
    MainWindow_SetStatusbarText(StatusbarPartMessage, on ? buf : _T("ARGON: карта извлечена"));
    MainWindow_UpdateMenu();
}
void MainWindow_DoConfComPort()
{
    WORD port = Settings_GetSerialTcpPort();
    if (!InputBoxComPort(g_hwnd, &port))
        return;
    Settings_SetSerialTcpPort(port);
    if (Settings_GetSerialTcp() && !Emulator_SetSerialTcp(true, port))
    {
        TCHAR msg[160];
        _sntprintf(msg, 159, _T("Не удалось открыть порт TCP 127.0.0.1:%u (занят другой программой?)."), (unsigned)port);
        msg[159] = 0;
        AlertWarning(msg);
    }
    MainWindow_UpdateMenu();
}

void MainWindow_DoEmulatorMouse()
{
    Settings_SetMouse(!Settings_GetMouse());

    MainWindow_UpdateMenu();
}

void MainWindow_DoFileLoadState()
{
    if (g_okEmulatorRunning)
    {
        Emulator_Stop();
        MainWindow_UpdateMenu();
    }

    TCHAR bufFileName[MAX_PATH];
    BOOL okResult = ShowOpenDialog(g_hwnd,
            _T("Open state image to load"),
            _T("NEONBTL state images (*.neonst)\0*.neonst\0All Files (*.*)\0*.*\0\0"),
            bufFileName);
    if (!okResult) return;

    if (!Emulator_LoadImage(bufFileName))
        return;

    MainWindow_UpdateAllViews();
    MainWindow_UpdateMenu();
}

void MainWindow_DoFileSaveState()
{
    TCHAR bufFileName[MAX_PATH];
    BOOL okResult = ShowSaveDialog(g_hwnd,
            _T("Save state image as"),
            _T("NEONBTL state images (*.neonst)\0*.neonst\0All Files (*.*)\0*.*\0\0"),
            _T("neonst"),
            bufFileName);
    if (! okResult) return;

    Emulator_SaveImage(bufFileName);
}

void MainWindow_DoFileScreenshot()
{
    TCHAR bufFileName[MAX_PATH];
    SYSTEMTIME st;
    ::GetSystemTime(&st);
    _sntprintf(bufFileName, sizeof(bufFileName) / sizeof(TCHAR) - 1,
            _T("%04d%02d%02d%02d%02d%02d%03d.png"),
            st.wYear, st.wMonth, st.wDay, st.wHour, st.wMinute, st.wSecond, st.wMilliseconds);

    if (!ScreenView_SaveScreenshot(bufFileName))
    {
        AlertWarning(_T("Failed to save screenshot bitmap."));
    }
}

void MainWindow_DoFileScreenshotToClipboard()
{
    HGLOBAL hDIB = ScreenView_GetScreenshotAsDIB();
    if (hDIB != NULL)
    {
        ::OpenClipboard(g_hwnd);
        ::EmptyClipboard();
        ::SetClipboardData(CF_DIB, hDIB);
        ::CloseClipboard();
    }
}

void MainWindow_DoFileScreenshotSaveAs()
{
    TCHAR bufFileName[MAX_PATH];
    BOOL okResult = ShowSaveDialog(g_hwnd,
            _T("Save screenshot as"),
            _T("PNG bitmaps (*.png)\0*.png\0BMP bitmaps (*.bmp)\0*.bmp\0TIFF bitmaps (*.tiff)\0*.tiff\0All Files (*.*)\0*.*\0\0"),
            _T("png"),
            bufFileName);
    if (! okResult) return;

    if (!ScreenView_SaveScreenshot(bufFileName))
    {
        AlertWarning(_T("Failed to save screenshot image."));
    }
}

// NEONBTL-NG: video recording to MP4 (H.264 + AAC; Emulator_StartRecording). Default file NEONBTL_YYYYMMDD_HHMMSS.mp4 in the
// current directory (where Screenshot puts its files); F9 starts without the dialog.
void MainWindow_DoFileRecordVideo(bool dialog)
{
    if (Emulator_IsRecording())
        return;
    TCHAR bufDir[MAX_PATH];
    if (::GetCurrentDirectory(MAX_PATH, bufDir) == 0)
        bufDir[0] = 0;
    SYSTEMTIME st;
    ::GetLocalTime(&st);
    TCHAR bufFileName[MAX_PATH];
    _sntprintf(bufFileName, MAX_PATH - 1, _T("NEONBTL_%04d%02d%02d_%02d%02d%02d.mp4"),
            st.wYear, st.wMonth, st.wDay, st.wHour, st.wMinute, st.wSecond);
    bufFileName[MAX_PATH - 1] = 0;
    if (dialog)
    {
        if (!ShowSaveDialogEx(g_hwnd, _T("Записать видео (MP4: H.264 + AAC)"),
                _T("MP4 video (*.mp4)\0*.mp4\0\0"), _T("mp4"), bufDir[0] ? bufDir : NULL, bufFileName))
            return;
        size_t len = _tcslen(bufFileName);  // MP4 only: other extension -> + ".mp4"
        if ((len < 4 || _tcsicmp(bufFileName + len - 4, _T(".mp4")) != 0) && len + 4 < MAX_PATH)
            _tcscat(bufFileName, _T(".mp4"));
    }
    else if (bufDir[0] != 0 && _tcslen(bufDir) + _tcslen(bufFileName) + 2 < MAX_PATH)
    {
        TCHAR full[MAX_PATH];
        _sntprintf(full, MAX_PATH - 1, _T("%s\\%s"), bufDir, bufFileName);
        full[MAX_PATH - 1] = 0;
        _tcscpy(bufFileName, full);
    }

    TCHAR msg[400];
    if (!Emulator_StartRecording(bufFileName, msg, 400))
    {
        MainWindow_SetStatusbarText(StatusbarPartMessage, _T("Запись видео не начата"));
        AlertWarning(msg);
    }
    else
        MainWindow_SetStatusbarText(StatusbarPartMessage, msg);
    MainWindow_UpdateMenu();
}

void MainWindow_DoFileRecordStop()
{
    TCHAR msg[400];
    bool ok = Emulator_StopRecording(msg, 400);
    MainWindow_SetStatusbarText(StatusbarPartMessage, msg);
    if (!ok)
        AlertWarning(msg);
    MainWindow_UpdateMenu();
}

void MainWindow_DoFileSettings()
{
    ShowSettingsDialog();
}

void MainWindow_DoEmulatorConf(NeonConfiguration configuration)
{
    // Check if configuration changed
    if (g_nEmulatorConfiguration == configuration)
        return;

    // Ask user -- we have to reset machine to change configuration
    if (!AlertOkCancel(_T("Reset required after configuration change.\nAre you agree?")))
        return;

    // Change configuration
    Emulator_InitConfiguration(configuration);

    Settings_SetConfiguration(configuration);

    MainWindow_UpdateMenu();
    MainWindow_UpdateWindowTitle();
    MainWindow_UpdateAllViews();

    MainWindow_CheckBkWinRam(true);  // NEONBTL-NG
}
// NEONBTL-NG: jumper BKWIN with RAM 2 MB -- the BK window (RAM block at 2 MB + A11..A0, ADR-0163) is in the absent bank 1:
// warning in the status bar (and a message box when alert), see emu-ng-fixes2.md §1
void MainWindow_CheckBkWinRam(bool alert)
{
    static bool shown = false;
    if (!NeonConfBkWinWithoutBank1(g_pBoard->GetConfiguration()))
    {
        if (shown)
            MainWindow_SetStatusbarText(StatusbarPartMessage, _T(""));
        shown = false;
        return;
    }
    MainWindow_SetStatusbarText(StatusbarPartMessage, _T("BKWIN: окно БК в отсутствующем банке; выберите 4 МБ"));
    shown = true;
    if (alert)
        AlertWarning(_T("Окно BKWIN включено, но ОЗУ 2 МБ.\n")
                _T("Окно БК (ОЗУ 2 МБ + A11…A0) указывает в отсутствующий банк 1: ")
                _T("чтение даёт 0, запись теряется — BKEMUL работать не будет.\n\n")
                _T("Нужно ОЗУ 4 МБ: Configuration → 4096 KB (или ключ /ram:4096)."));
}
void MainWindow_DoEmulatorConfBkWindow()
{
    int conf = Settings_GetConfiguration();
    MainWindow_DoEmulatorConf((NeonConfiguration)(conf ^ NEON_COPT_BKWIN));
}
void MainWindow_DoEmulatorConfRomFile()
{
    TCHAR bufFileName[MAX_PATH];
    Settings_GetRomFilePath(bufFileName);
    OPENFILENAME ofn;
    ZeroMemory(&ofn, sizeof(ofn));
    ofn.lStructSize = sizeof(ofn);
    ofn.hwndOwner = g_hwnd;
    ofn.hInstance = g_hInst;
    ofn.lpstrTitle = _T("ROM image (16384 bytes)");
    ofn.lpstrFilter = _T("ROM images (*.rom;*.bin)\0*.rom;*.bin\0All Files (*.*)\0*.*\0\0");
    ofn.Flags = OFN_FILEMUSTEXIST | OFN_NOCHANGEDIR;
    ofn.lpstrFile = bufFileName;
    ofn.nMaxFile = sizeof(bufFileName) / sizeof(TCHAR);
    if (!GetOpenFileName(&ofn))
        return;
    Settings_SetRomFilePath(bufFileName);
    {
        if (!AlertOkCancel(_T("Reset required to load the new ROM.\nAre you agree?")))
            return;
        Emulator_InitConfiguration(g_nEmulatorConfiguration);
        MainWindow_UpdateAllViews();
    }
}

void MainWindow_DoEmulatorConfRam(int command)
{
    uint32_t memsize = 512;
    uint32_t bankbits = 1 << 4;
    switch (command)
    {
    default:
    case ID_CONF_RAM512:  memsize = 512; bankbits = 1 << 4; break;
    case ID_CONF_RAM1024: memsize = 1024; bankbits = (1 << 4) | (1 << 6); break;
    case ID_CONF_RAM2048: memsize = 2048; bankbits = 2 << 4; break;
    case ID_CONF_RAM512N2048: memsize = 512 + 2048; bankbits = (1 << 4) | (2 << 6); break;
    case ID_CONF_RAM2048N512: memsize = 2048 + 512; bankbits = (2 << 4) | (1 << 6); break;
    case ID_CONF_RAM4096: memsize = 4096; bankbits = (2 << 4) | (2 << 6); break;
    }
    NeonConfiguration conf = (NeonConfiguration)(
            (Settings_GetConfiguration() & ~(NEON_COPT_RAMSIZE_MASK | NEON_COPT_RAMBANK0_MASK | NEON_COPT_RAMBANK1_MASK))
            | memsize | bankbits);
    MainWindow_DoEmulatorConf(conf);
}

void MainWindow_DoFileSettingsColors()
{
    if (ShowSettingsColorsDialog())
    {
        RedrawWindow(g_hwnd, NULL, NULL, RDW_ERASE | RDW_INVALIDATE | RDW_ALLCHILDREN);
    }
}

void MainWindow_DoEmulatorFloppy(int slot)
{
    BOOL okImageAttached = g_pBoard->IsFloppyImageAttached(slot);
    if (okImageAttached)
    {
        g_pBoard->DetachFloppyImage(slot);
        Settings_SetFloppyFilePath(slot, NULL);
    }
    else
    {
        // File Open dialog
        TCHAR bufFileName[MAX_PATH];
        *bufFileName = 0;
        OPENFILENAME ofn;
        ZeroMemory(&ofn, sizeof(ofn));
        ofn.lStructSize = sizeof(ofn);
        ofn.hwndOwner = g_hwnd;
        ofn.hInstance = g_hInst;
        ofn.lpstrTitle = _T("Open floppy image to attach");
        ofn.lpstrFilter = _T("Neon floppy images (*.dsk)\0*.dsk\0All Files (*.*)\0*.*\0\0");
        ofn.Flags = OFN_FILEMUSTEXIST | OFN_NOCHANGEDIR;
        ofn.lpstrFile = bufFileName;
        ofn.nMaxFile = sizeof(bufFileName) / sizeof(TCHAR);

        BOOL okResult = GetOpenFileName(&ofn);
        if (! okResult) return;

        if (! g_pBoard->AttachFloppyImage(slot, bufFileName))
        {
            AlertWarning(_T("Failed to attach floppy image."));
            return;
        }
        Settings_SetFloppyFilePath(slot, bufFileName);
    }
    MainWindow_UpdateMenu();
}


void MainWindow_DoEmulatorHardDrive()
{
    BOOL okLoaded = g_pBoard->IsHardImageAttached();
    if (okLoaded)
    {
        g_pBoard->DetachHardImage();
        Settings_SetHardFilePath(NULL);
    }
    else
    {
        // Select HDD disk image
        TCHAR bufFileName[MAX_PATH];
        BOOL okResult = ShowOpenDialog(g_hwnd,
                _T("Open HDD image"),
                _T("UKNC HDD images (*.img)\0*.img\0All Files (*.*)\0*.*\0\0"),
                bufFileName);
        if (! okResult) return;

        // Attach HDD disk image
        if (!g_pBoard->AttachHardImage(bufFileName))
        {
            AlertWarning(_T("Failed to attach the HDD image."));
            return;
        }

        Settings_SetHardFilePath(bufFileName);
    }
    MainWindow_UpdateMenu();
}

void MainWindow_OnToolbarGetInfoTip(LPNMTBGETINFOTIP lpnm)
{
    int commandId = lpnm->iItem;

    if (commandId == ID_FILE_RECORDQUICK)  // NEONBTL-NG
    {
        _tcsncpy_s(lpnm->pszText, lpnm->cchTextMax, Emulator_IsRecording() ?
                _T("Остановить запись видео (F9)") : _T("Записать видео, MP4 в текущий каталог (F9)"), _TRUNCATE);
        return;
    }
    if (commandId == ID_FILE_SCREENSHOT)
    {
        _tcsncpy_s(lpnm->pszText, lpnm->cchTextMax, _T("Снимок экрана, PNG в текущий каталог"), _TRUNCATE);
        return;
    }
    if (commandId == ID_EMULATOR_FLOPPY0 || commandId == ID_EMULATOR_FLOPPY1)
    {
        int floppyslot = 0;
        switch (commandId)
        {
        case ID_EMULATOR_FLOPPY0: floppyslot = 0; break;
        case ID_EMULATOR_FLOPPY1: floppyslot = 1; break;
        }

        if (g_pBoard->IsFloppyImageAttached(floppyslot))
        {
            TCHAR buffilepath[MAX_PATH];
            Settings_GetFloppyFilePath(floppyslot, buffilepath);

            LPCTSTR lpFileName = GetFileNameFromFilePath(buffilepath);
            _tcsncpy_s(lpnm->pszText, 80, lpFileName, _TRUNCATE);
        }
    }
}

void MainWindow_UpdateAllViews()
{
    // Update cached values in views
    Emulator_OnUpdate();
    DebugView_OnUpdate();
    DisasmView_OnUpdate();
    InstrHistoryView_OnUpdate();
    ConsoleView_OnUpdate();

    // Update screen
    InvalidateRect(g_hwndScreen, NULL, TRUE);

    // Update debug windows
    if (g_hwndDebug != NULL)
        InvalidateRect(g_hwndDebug, NULL, TRUE);
    if (g_hwndDisasm != NULL)
        InvalidateRect(g_hwndDisasm, NULL, TRUE);
    if (g_hwndInstrHistory != NULL)
        InvalidateRect(g_hwndInstrHistory, NULL, TRUE);
    if (g_hwndMemory != NULL)
        InvalidateRect(g_hwndMemory, NULL, TRUE);
    //if (g_hwndMemoryMap != NULL)
    //    InvalidateRect(g_hwndMemoryMap, NULL, TRUE);
}

void MainWindow_SetToolbarImage(int commandId, int imageIndex)
{
    TBBUTTONINFO info;
    info.cbSize = sizeof(info);
    info.iImage = imageIndex;
    info.dwMask = TBIF_IMAGE;
    SendMessage(m_hwndToolbar, TB_SETBUTTONINFO, commandId, (LPARAM) &info);
}

void MainWindow_SetStatusbarText(int part, LPCTSTR message)
{
    SendMessage(m_hwndStatusbar, SB_SETTEXT, part, (LPARAM) message);
}
void MainWindow_SetStatusbarBitmap(int part, UINT resourceId)
{
    SendMessage(m_hwndStatusbar, SB_SETTEXT, part | SBT_OWNERDRAW, (LPARAM) resourceId);
}
void MainWindow_SetStatusbarIcon(int part, HICON hIcon)
{
    SendMessage(m_hwndStatusbar, SB_SETICON, part, (LPARAM) hIcon);
}


//////////////////////////////////////////////////////////////////////
