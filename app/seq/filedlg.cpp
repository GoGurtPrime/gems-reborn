// filedlg.cpp - the Windows open/save dialogs for MIDI files (the app's own
// dialogs in app.cpp only pick folders and .MOD files).
#define NOMINMAX
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#include <shlobj.h>

#include <string>

#include "filedlg.h"

static bool run(bool save, const std::string &suggest, std::string &out)
{
    IFileDialog *dlg = nullptr;
    if (FAILED(CoCreateInstance(save ? CLSID_FileSaveDialog : CLSID_FileOpenDialog, nullptr, CLSCTX_ALL,
                                save ? __uuidof(IFileSaveDialog) : __uuidof(IFileOpenDialog), (void **)&dlg)))
        return false;
    DWORD opts = 0;
    dlg->GetOptions(&opts);
    dlg->SetOptions(opts | FOS_FORCEFILESYSTEM | (save ? FOS_OVERWRITEPROMPT : FOS_FILEMUSTEXIST));
    COMDLG_FILTERSPEC f[] = { { L"Standard MIDI files (*.mid, *.midi)", L"*.mid;*.midi" }, { L"All files", L"*.*" } };
    dlg->SetFileTypes(2, f);
    dlg->SetTitle(save ? L"Export the sequence as a MIDI file" : L"Import a MIDI file into a new sequence");
    if (save) {
        dlg->SetDefaultExtension(L"mid");
        std::wstring w(suggest.begin(), suggest.end());
        dlg->SetFileName(w.c_str());
    }
    bool ok = false;
    if (SUCCEEDED(dlg->Show(nullptr))) {
        IShellItem *item = nullptr;
        if (SUCCEEDED(dlg->GetResult(&item))) {
            PWSTR w = nullptr;
            if (SUCCEEDED(item->GetDisplayName(SIGDN_FILESYSPATH, &w))) {
                char buf[1024];
                if (WideCharToMultiByte(CP_UTF8, 0, w, -1, buf, sizeof buf, nullptr, nullptr)) { out = buf; ok = true; }
                CoTaskMemFree(w);
            }
            item->Release();
        }
    }
    dlg->Release();
    return ok;
}

bool pick_midi_open(std::string &out) { return run(false, "", out); }
bool pick_midi_save(std::string &out, const std::string &suggest) { return run(true, suggest, out); }
