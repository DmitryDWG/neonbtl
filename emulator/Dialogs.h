/*  This file is part of NEONBTL.
    NEONBTL is free software: you can redistribute it and/or modify it under the terms
of the GNU Lesser General Public License as published by the Free Software Foundation,
either version 3 of the License, or (at your option) any later version.
    NEONBTL is distributed in the hope that it will be useful, but WITHOUT ANY WARRANTY;
without even the implied warranty of MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.
See the GNU Lesser General Public License for more details.
    You should have received a copy of the GNU Lesser General Public License along with
NEONBTL. If not, see <http://www.gnu.org/licenses/>. */

// Dialogs.h

#pragma once

//////////////////////////////////////////////////////////////////////


void ShowAboutBox();
void ShowCommandLineHelpBox();

// Input octal value
//   strTitle - dialog caption
//   strPrompt - label text
BOOL InputBoxOctal(HWND hwndOwner, LPCTSTR strTitle, WORD* pValue);
// NEONBTL-NG: TCP port of the serial console (decimal 1..65535)
BOOL InputBoxComPort(HWND hwndOwner, WORD* pPort);

BOOL ShowSaveDialog(HWND hwndOwner, LPCTSTR strTitle, LPCTSTR strFilter, LPCTSTR strDefExt, TCHAR* bufFileName);
// NEONBTL-NG: bufFileName (MAX_PATH) holds the proposed file name on input; strInitialDir may be NULL
BOOL ShowSaveDialogEx(HWND hwndOwner, LPCTSTR strTitle, LPCTSTR strFilter, LPCTSTR strDefExt, LPCTSTR strInitialDir, TCHAR* bufFileName);
BOOL ShowOpenDialog(HWND hwndOwner, LPCTSTR strTitle, LPCTSTR strFilter, TCHAR* bufFileName);

void ShowSettingsDialog();
BOOL ShowSettingsColorsDialog();


//////////////////////////////////////////////////////////////////////
