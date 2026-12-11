/*  This file is part of NEONBTL.
    NEONBTL is free software: you can redistribute it and/or modify it under the terms
of the GNU Lesser General Public License as published by the Free Software Foundation,
either version 3 of the License, or (at your option) any later version.
    NEONBTL is distributed in the hope that it will be useful, but WITHOUT ANY WARRANTY;
without even the implied warranty of MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.
See the GNU Lesser General Public License for more details.
    You should have received a copy of the GNU Lesser General Public License along with
NEONBTL. If not, see <http://www.gnu.org/licenses/>. */

// Main.cpp : Defines the entry point for the application.

#include "stdafx.h"
#include <commdlg.h>
#include <crtdbg.h>
#include <Vfw.h>
#include <CommCtrl.h>
#include <shellapi.h>
#include <timeapi.h>

#include "Main.h"
#include "Emulator.h"
#include "emubase/Emubase.h"  // NEONBTL-NG: CProcessor::SetTimingNeonBtl (ADR-0187)
#include "Views.h"
#include "util/BitmapFile.h"

//////////////////////////////////////////////////////////////////////
// Global Variables

HINSTANCE g_hInst = NULL; // current instance
HWND g_hwnd = NULL;
long m_nMainLastFrameTicks = 0;
int g_nFaststartFrames = 0;
WORD g_wFaststartSavedSpeed = 1;


//////////////////////////////////////////////////////////////////////
// Forward declarations

BOOL InitInstance(HINSTANCE, int);
void DoneInstance();
void ParseCommandLine();

LPCTSTR g_CommandLineHelp =
    _T("Usage: NEONBTL [options]\r\n\r\n")
    _T("Command line options:\r\n\r\n")
    _T("/h /help\r\n\tShow command line options (this box)\r\n")
    _T("/autostart /autostarton\r\n\tStart emulation on window open\r\n")
    _T("/noautostart /autostartoff\r\n\tDo not start emulation on window open\r\n")
    _T("/faststart:S\r\n\tWith /autostart, run at max speed for S seconds then restore normal speed\r\n")
    _T("/debug /debugon /debugger\r\n\tSwitch to debug mode\r\n")
    _T("/nodebug /debugoff\r\n\tSwitch off the debug mode\r\n")
    _T("/sound /soundon\r\n\tTurn sound on\r\n")
    _T("/nosound /soundoff\r\n\tTurn sound off\r\n")
    _T("/diskN:filePath\r\n\tAttach disk image, N=0..1\r\n")
    _T("/hard:filePath\r\n\tAttach hard disk image\r\n")
    // NEONBTL-NG
    _T("/bkwin /nobkwin\r\n\tRDC: окно BKWIN (окно регистров БК 177700-177777): USER 177700-177777 = эмулируемые регистры + ОЗУ 2 МБ\r\n")
    _T("/rom:filePath\r\n\tROM image, 16384 bytes (default: built-in VPO 3F)\r\n")
    _T("/ram:N\r\n\tRAM size in KB: 512, 1024, 2048, 4096\r\n")
    _T("/com:tcp:PORT /com:tcp /com:off\r\n\tSerial port (KR580VV51A) as a TCP console on 127.0.0.1:PORT (default 2311); PuTTY: Raw, 127.0.0.1, PORT\r\n")
    _T("/sound:mono /sound:stereo\r\n\tSound output: original speaker (KT972A) / RDC stereo mod\r\n")
    _T("/t16 /card:ym-net /t16:off /card:none\r\n\tARGON slot card: YM2149F + virtual modem, registers 161500-161577, INT7\r\n")
    _T("/t16clock:HZ /t16stereo:mono|abc|acb /t16net:any|local\r\n\tARGON: YM clock (default 1750000), stereo (default acb), ATDT to any address or 127.0.0.1 only (default)\r\n")
    _T("/cputiming:board /cputiming:neonbtl\r\n\tCPU instruction timings: calibrated on the live Neon (default, ADR-0187) / as NeonBTL\r\n");


//////////////////////////////////////////////////////////////////////


int APIENTRY _tWinMain(
    HINSTANCE hInstance,
    HINSTANCE hPrevInstance,
    LPTSTR    lpCmdLine,
    int       nCmdShow)
{
    UNREFERENCED_PARAMETER(hPrevInstance);
    UNREFERENCED_PARAMETER(lpCmdLine);

#ifdef _DEBUG
    _CrtSetDbgFlag(_CRTDBG_ALLOC_MEM_DF);
    int n = 0;
    _CrtSetBreakAlloc(n);
#endif

    g_hInst = hInstance; // Store instance handle in our global variable

    LARGE_INTEGER nFrameStartTime;
    nFrameStartTime.QuadPart = 0;

    // Initialize global strings
    LoadString(g_hInst, IDS_APP_TITLE, g_szTitle, MAX_LOADSTRING);
    LoadString(g_hInst, IDC_APPLICATION, g_szWindowClass, MAX_LOADSTRING);
    MainWindow_RegisterClass();

    // Perform application initialization
    if (! InitInstance(hInstance, nCmdShow))
        return FALSE;

    HACCEL hAccelTable = ::LoadAccelerators(hInstance, MAKEINTRESOURCE(IDC_APPLICATION));

    if (Option_ShowHelp)
        ::PostMessage(g_hwnd, WM_COMMAND, ID_HELP_COMMAND_LINE_HELP, NULL);

    if (g_nFaststartFrames > 0)
    {
        g_wFaststartSavedSpeed = Settings_GetRealSpeed();
        Settings_SetRealSpeed(0);
        Emulator_SetSpeed(0);
        MainWindow_UpdateMenu();
    }

    LARGE_INTEGER nPerformanceFrequency;
    ::QueryPerformanceFrequency(&nPerformanceFrequency);

    TIMECAPS caps;
    VERIFY(!::timeGetDevCaps(&caps, sizeof(caps)));
    VERIFY(!::timeBeginPeriod(caps.wPeriodMin));

    // Main message loop
    MSG msg;
    for (;;)
    {
        ::QueryPerformanceCounter(&nFrameStartTime);

        if (!g_okEmulatorRunning)
            ::Sleep(1);
        else
        {
            if (!Emulator_SystemFrame())  // Breakpoint hit
            {
                Emulator_Stop();
                if (g_nFaststartFrames > 0)
                    Main_CancelFastStart();
                // Turn on debugger if not yet
                if (!Settings_GetDebug())
                    ::PostMessage(g_hwnd, WM_COMMAND, ID_VIEW_DEBUG, 0);
                else
                    ::FlashWindow(g_hwnd, TRUE);
            }

            if (g_nFaststartFrames > 0)
            {
                g_nFaststartFrames--;
                if (g_nFaststartFrames == 0)
                    Main_CancelFastStart();
            }

            ScreenView_RedrawScreen();
        }

        // Process all queue
        while (::PeekMessage( &msg, NULL, 0, 0, PM_REMOVE ))
        {
            if (msg.message == WM_QUIT)
                goto endprog;

            if (::TranslateAccelerator(g_hwnd, hAccelTable, &msg))
                continue;

            ::TranslateMessage(&msg);
            ::DispatchMessage(&msg);
        }

        if (g_okEmulatorRunning && !Settings_GetSound())
        {
            WORD speed = Settings_GetRealSpeed();
            if (speed == 0)
                ;  // Speed MAX, consume 100% of one CPU core
            else
            {
                LONGLONG nFrameDelay;
                switch (speed)
                {
                case 0x7ffd: nFrameDelay = 1000ll / FRAMERATE * 10; break;  // Speed 10%
                case 0x7ffe: nFrameDelay = 1000ll / FRAMERATE * 4;  break;  // Speed 25%
                case 0x7fff: nFrameDelay = 1000ll / FRAMERATE * 2;  break;  // Speed 50%
                case 2:      nFrameDelay = 1000ll / FRAMERATE / 2;  break;  // Speed 200%
                case 3:      nFrameDelay = 1000ll / FRAMERATE / 4;  break;  // Speed 400%
                default:  // Speed 100%
                    nFrameDelay = 1000ll / FRAMERATE;  // 1000 millisec / 50 = 20 millisec
                    break;
                }

                for (;;)
                {
                    LARGE_INTEGER nFrameFinishTime;  // Frame start time
                    ::QueryPerformanceCounter(&nFrameFinishTime);
                    LONGLONG nTimeElapsed = (nFrameFinishTime.QuadPart - nFrameStartTime.QuadPart)
                            * 1000ll / nPerformanceFrequency.QuadPart;
                    if (nTimeElapsed < 0 || nTimeElapsed >= nFrameDelay)
                        break;
                    LONGLONG nDelayRemaining = nFrameDelay - nTimeElapsed;
                    ::Sleep((nDelayRemaining <= 2) ? 0 : (DWORD)(nDelayRemaining / 2));
                }
            }
        }

        //// Time bomb for perfomance analysis
        //if (Emulator_GetUptime() >= 300)  // 5 minutes
        //    ::PostQuitMessage(0);
    }
endprog:

    ::timeEndPeriod(caps.wPeriodMin);
    DoneInstance();

#ifdef _DEBUG
    if (_CrtDumpMemoryLeaks())
        ::MessageBeep(MB_ICONEXCLAMATION);
#endif

    return (int) msg.wParam;
}

// Saves instance handle and creates main window
BOOL InitInstance(HINSTANCE /*hInstance*/, int /*nCmdShow*/)
{
    INITCOMMONCONTROLSEX ics;  ics.dwSize = sizeof(ics);
    ics.dwICC = ICC_WIN95_CLASSES | ICC_TAB_CLASSES;
    InitCommonControlsEx(&ics);

    BitmapFile_Init();

#if !defined(PRODUCT)
    DebugLogClear();
#endif
    Settings_Init();

    ParseCommandLine();  // Override settings by command-line option if needed

    if (!Emulator_Init())
        return FALSE;

    int conf = Settings_GetConfiguration();
    //if (conf == 0) //TODO
    if (!Emulator_InitConfiguration((NeonConfiguration)conf))
        return FALSE;

    Emulator_SetTimer64or50(Settings_GetTimer64or50() != 0);
    Emulator_SetSound(Settings_GetSound() != 0);
    Emulator_SetCovox(Settings_GetSoundCovox() != 0);
    Emulator_SetSoundMode(Settings_GetSoundMode());  // NEONBTL-NG
    Emulator_SetCardT16(Settings_GetCardT16() != 0);  // NEONBTL-NG ARGON
    if (Settings_GetSerialTcp())  // NEONBTL-NG: TCP console of the serial port
        Emulator_SetSerialTcp(true, Settings_GetSerialTcpPort());

    if (!CreateMainWindow())
        return FALSE;

    MainWindow_CheckBkWinRam(true);  // NEONBTL-NG: BKWIN with RAM 2 MB (key /bkwin, NEONBTL.ini)

    return TRUE;
}

// Instance finalization
void DoneInstance()
{
    ScreenView_Done();
    DisasmView_Done();

    Emulator_Done();

    BitmapFile_Done();

    Settings_Done();
}

void Main_CancelFastStart()
{
    g_nFaststartFrames = 0;
    Settings_SetRealSpeed(g_wFaststartSavedSpeed);
    Emulator_SetSpeed(g_wFaststartSavedSpeed);
    MainWindow_UpdateMenu();
}

void ParseCommandLine()
{
    LPTSTR commandline = ::GetCommandLine();

    int argnum = 0;
    LPTSTR* args = CommandLineToArgvW(commandline, &argnum);

    for (int curargn = 1; curargn < argnum; curargn++)
    {
        LPTSTR arg = args[curargn];

        if (_tcscmp(arg, _T("/help")) == 0 || _tcscmp(arg, _T("/h")) == 0)
        {
            Option_ShowHelp = true;
        }
        else if (_tcscmp(arg, _T("/autostart")) == 0 || _tcscmp(arg, _T("/autostarton")) == 0)
        {
            Settings_SetAutostart(TRUE);
        }
        else if (_tcscmp(arg, _T("/autostartoff")) == 0 || _tcscmp(arg, _T("/noautostart")) == 0)
        {
            Settings_SetAutostart(FALSE);
        }
        else if (_tcslen(arg) > 11 && _tcsncmp(arg, _T("/faststart:"), 11) == 0)  // "/faststart:S", S = seconds
        {
            int secs = _ttoi(arg + 11);
            if (secs > 0)
                g_nFaststartFrames = secs * FRAMERATE;
        }
        else if (_tcscmp(arg, _T("/debug")) == 0 || _tcscmp(arg, _T("/debugon")) == 0 || _tcscmp(arg, _T("/debugger")) == 0)
        {
            Settings_SetDebug(TRUE);
        }
        else if (_tcscmp(arg, _T("/debugoff")) == 0 || _tcscmp(arg, _T("/nodebug")) == 0)
        {
            Settings_SetDebug(FALSE);
        }
        else if (_tcscmp(arg, _T("/sound")) == 0 || _tcscmp(arg, _T("/soundon")) == 0)
        {
            Settings_SetSound(TRUE);
        }
        else if (_tcscmp(arg, _T("/soundoff")) == 0 || _tcscmp(arg, _T("/nosound")) == 0)
        {
            Settings_SetSound(FALSE);
        }
        else if (_tcslen(arg) > 7 && _tcsncmp(arg, _T("/disk"), 5) == 0)  // "/diskN:filePath", N=0..1
        {
            if (arg[5] >= _T('0') && arg[5] <= _T('1') && arg[6] == ':')
            {
                int slot = arg[5] - _T('0');
                LPCTSTR filePath = arg + 7;
                Settings_SetFloppyFilePath(slot, filePath);
            }
        }
        else if (_tcslen(arg) > 6 && _tcsncmp(arg, _T("/hard:"), 6) == 0)  // "/hard:filePath"
        {
            LPCTSTR filePath = arg + 6;
            Settings_SetHardFilePath(filePath);
        }
        else if (_tcscmp(arg, _T("/bkwin")) == 0)
            Settings_SetConfiguration(Settings_GetConfiguration() | NEON_COPT_BKWIN);
        else if (_tcscmp(arg, _T("/nobkwin")) == 0)
            Settings_SetConfiguration(Settings_GetConfiguration() & ~NEON_COPT_BKWIN);
        else if (_tcslen(arg) > 5 && _tcsncmp(arg, _T("/rom:"), 5) == 0)  // "/rom:filePath"
            Settings_SetRomFilePath(arg + 5);
        else if (_tcslen(arg) > 5 && _tcsncmp(arg, _T("/ram:"), 5) == 0)  // "/ram:KB"
        {
            int kb = _ttoi(arg + 5);
            if (kb == 512 || kb == 1024 || kb == 2048 || kb == 4096)  // 16384: NG only (ADR-0207), normalized below
            {
                Settings_SetConfiguration(NeonConfSetRam(Settings_GetConfiguration(), kb));
            }
        }
        // NEONBTL-NG: serial port TCP console, sound output mode
        else if (_tcscmp(arg, _T("/com:off")) == 0)
            Settings_SetSerialTcp(FALSE);
        else if (_tcscmp(arg, _T("/com:tcp")) == 0)
            Settings_SetSerialTcp(TRUE);
        else if (_tcslen(arg) > 9 && _tcsncmp(arg, _T("/com:tcp:"), 9) == 0)  // "/com:tcp:PORT"
        {
            int port = _ttoi(arg + 9);
            if (port > 0 && port <= 65535)
            {
                Settings_SetSerialTcpPort((WORD)port);
                Settings_SetSerialTcp(TRUE);
            }
        }
        else if (_tcscmp(arg, _T("/sound:mono")) == 0)
            Settings_SetSoundMode(NEON_SOUND_MONO_SPEAKER);
        else if (_tcscmp(arg, _T("/sound:stereo")) == 0)
            Settings_SetSoundMode(NEON_SOUND_STEREO_RDC);
        else if (_tcscmp(arg, _T("/t16")) == 0 || _tcscmp(arg, _T("/card:ym-net")) == 0)  // NEONBTL-NG ARGON
            Settings_SetCardT16(TRUE);
        else if (_tcscmp(arg, _T("/t16:off")) == 0 || _tcscmp(arg, _T("/not16")) == 0 || _tcscmp(arg, _T("/card:none")) == 0)
            Settings_SetCardT16(FALSE);
        else if (_tcslen(arg) > 10 && _tcsncmp(arg, _T("/t16clock:"), 10) == 0)
        {
            long hz = _tcstol(arg + 10, nullptr, 10);
            if (hz >= 100000 && hz <= 4000000)
                Settings_SetCardT16Clock((DWORD)hz);
        }
        else if (_tcscmp(arg, _T("/t16stereo:mono")) == 0)
            Settings_SetCardT16Stereo(0);
        else if (_tcscmp(arg, _T("/t16stereo:abc")) == 0)
            Settings_SetCardT16Stereo(1);
        else if (_tcscmp(arg, _T("/t16stereo:acb")) == 0)
            Settings_SetCardT16Stereo(2);
        else if (_tcscmp(arg, _T("/t16net:any")) == 0)
            Settings_SetCardT16NetAny(TRUE);
        else if (_tcscmp(arg, _T("/t16net:local")) == 0)
            Settings_SetCardT16NetAny(FALSE);
        else if (_tcscmp(arg, _T("/cputiming:neonbtl")) == 0)  // NEONBTL-NG (ADR-0187): instruction timings as NeonBTL
            CProcessor::SetTimingNeonBtl(true);
        else if (_tcscmp(arg, _T("/cputiming:board")) == 0)  // calibrated on the live board (the default)
            CProcessor::SetTimingNeonBtl(false);
        //TODO: "/state:filepath" or "filepath.neonst"
    }

    if (g_nFaststartFrames > 0 && !Settings_GetAutostart())  // /faststart works only with /autostart
        g_nFaststartFrames = 0;

    ::LocalFree(args);
}


//////////////////////////////////////////////////////////////////////
