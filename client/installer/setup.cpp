// MuzimiPlay 轻量安装程序（Win32 + zlib，无第三方依赖）
// 结构：安装器 exe = [stub][payload][footer(20 字节)]
//   footer = "MZPE" + payloadSize(8) + stubSize(8)
// payload = "MZPK" + version(4) + fileCount(4) + N 个 entry
//   entry = pathLen(4) + path(UTF-8) + origSize(8) + compSize(8) + method(4) + data
//   method: 0=store 1=raw deflate

#define UNICODE
#define _UNICODE
#include <windows.h>
#include <commctrl.h>
#include <shlobj.h>
#include <shellapi.h>
#include <zlib.h>
#include <cstdio>
#include <cstdint>
#include <cstring>
#include <string>
#include <vector>
#include <algorithm>

// ---------------- 资源 ID ----------------
#define IDD_SETUP        101
#define IDC_PATH         1001
#define IDC_BROWSE       1002
#define IDC_PROGRESS     1003
#define IDC_STATUS       1004
#define IDC_LAUNCH       1005
#define IDC_TITLE        1006
#define IDC_PATHLABEL    1007

#define WM_PROGRESS      (WM_APP + 1)
#define WM_INSTALL_DONE  (WM_APP + 2)
#define WM_INSTALL_FAIL  (WM_APP + 3)

#define APP_NAME         L"MuzimiPlay"
#define APP_VERSION      L"1.0.0"
#define UNINST_KEY       L"Software\\Microsoft\\Windows\\CurrentVersion\\Uninstall\\MuzimiPlay"
#define REG_ROOT         HKEY_CURRENT_USER

static HINSTANCE gInst = nullptr;
static HWND gDlg = nullptr;
static std::wstring gInstallDir;
static bool gSilent = false;
static bool gLaunchAfter = true;
static bool gRunning = false;

static std::string gError;

// ---------------- 小工具 ----------------
static std::wstring Utf8ToWide(const std::string& s)
{
    if(s.empty()) return std::wstring();
    int n = MultiByteToWideChar(CP_UTF8, 0, s.c_str(), (int)s.size(), nullptr, 0);
    std::wstring w(n, L'\0');
    MultiByteToWideChar(CP_UTF8, 0, s.c_str(), (int)s.size(), &w[0], n);
    return w;
}

static std::wstring GetSelfPath()
{
    wchar_t buf[MAX_PATH * 2] = {0};
    GetModuleFileNameW(nullptr, buf, MAX_PATH * 2);
    return std::wstring(buf);
}

static void EnsureDir(const std::wstring& dir)
{
    if(dir.empty()) return;
    std::wstring cur;
    for(size_t i = 0; i < dir.size(); ++i)
    {
        cur.push_back(dir[i]);
        if(dir[i] == L'\\' || i + 1 == dir.size())
        {
            if(cur.size() > 2 || (cur.size() == 2 && cur[1] != L':'))
                CreateDirectoryW(cur.c_str(), nullptr);
        }
    }
}

static std::wstring ParentDir(const std::wstring& path)
{
    size_t p = path.find_last_of(L'\\');
    if(p == std::wstring::npos) return std::wstring();
    return path.substr(0, p);
}

static bool WriteAll(HANDLE h, const void* data, size_t len)
{
    const char* p = (const char*)data;
    while(len > 0)
    {
        DWORD chunk = (DWORD)std::min<size_t>(len, 1 << 20);
        DWORD written = 0;
        if(!WriteFile(h, p, chunk, &written, nullptr) || written != chunk)
            return false;
        p += chunk;
        len -= chunk;
    }
    return true;
}

static bool CopyFileRangeTo(FILE* fp, uint64_t size, HANDLE hOut)
{
    std::vector<char> buf(1 << 20);
    while(size > 0)
    {
        size_t n = (size_t)std::min<uint64_t>(size, buf.size());
        if(fread(buf.data(), 1, n, fp) != n) return false;
        if(!WriteAll(hOut, buf.data(), n)) return false;
        size -= n;
    }
    return true;
}

static bool InflateToFile(FILE* fp, uint64_t compSize, uint64_t origSize, HANDLE hOut)
{
    z_stream zs;
    memset(&zs, 0, sizeof(zs));
    if(inflateInit2(&zs, -MAX_WBITS) != Z_OK) { gError = "解压初始化失败"; return false; }

    std::vector<unsigned char> in(1 << 16), out(1 << 16);
    uint64_t remaining = compSize, written = 0;
    bool ok = true, finished = false;

    while(!finished)
    {
        size_t got = 0;
        if(remaining > 0)
        {
            size_t toRead = (size_t)std::min<uint64_t>(remaining, in.size());
            got = fread(in.data(), 1, toRead, fp);
            if(got != toRead) { gError = "读取安装包失败"; ok = false; break; }
            remaining -= got;
        }
        zs.next_in = in.data();
        zs.avail_in = (uInt)got;

        do
        {
            zs.next_out = out.data();
            zs.avail_out = (uInt)out.size();
            int ret = inflate(&zs, Z_NO_FLUSH);
            if(ret != Z_OK && ret != Z_STREAM_END && ret != Z_BUF_ERROR)
            {
                gError = "数据解压失败";
                ok = false;
                break;
            }
            size_t have = out.size() - zs.avail_out;
            if(have > 0)
            {
                if(!WriteAll(hOut, out.data(), have)) { gError = "写入文件失败"; ok = false; break; }
                written += have;
            }
            if(ret == Z_STREAM_END) { finished = true; break; }
        } while(zs.avail_out == 0 || zs.avail_in > 0);

        if(!ok) break;
        if(remaining == 0 && zs.avail_in == 0 && !finished)
        {
            // 数据读尽但流未结束：再跑一次收尾
            zs.next_in = in.data();
            zs.avail_in = 0;
            zs.next_out = out.data();
            zs.avail_out = (uInt)out.size();
            int ret = inflate(&zs, Z_FINISH);
            size_t have = out.size() - zs.avail_out;
            if(have > 0)
            {
                if(!WriteAll(hOut, out.data(), have)) { gError = "写入文件失败"; ok = false; }
                written += have;
            }
            if(ret == Z_STREAM_END || ret == Z_BUF_ERROR) finished = true;
            else { gError = "安装包数据不完整"; ok = false; }
            break;
        }
    }

    inflateEnd(&zs);
    if(ok && written != origSize) { gError = "文件大小校验失败"; ok = false; }
    return ok;
}

// ---------------- 快捷方式 ----------------
static bool CreateShortcut(const std::wstring& target, const std::wstring& linkPath,
                           const std::wstring& workDir, const std::wstring& desc)
{
    CoInitialize(nullptr);
    IShellLinkW* pLink = nullptr;
    HRESULT hr = CoCreateInstance(CLSID_ShellLink, nullptr, CLSCTX_INPROC_SERVER,
                                  IID_IShellLinkW, (void**)&pLink);
    if(FAILED(hr) || !pLink) { CoUninitialize(); return false; }

    pLink->SetPath(target.c_str());
    if(!workDir.empty()) pLink->SetWorkingDirectory(workDir.c_str());
    if(!desc.empty()) pLink->SetDescription(desc.c_str());
    pLink->SetIconLocation(target.c_str(), 0);

    IPersistFile* pFile = nullptr;
    hr = pLink->QueryInterface(IID_IPersistFile, (void**)&pFile);
    bool ok = false;
    if(SUCCEEDED(hr) && pFile)
    {
        ok = SUCCEEDED(pFile->Save(linkPath.c_str(), TRUE));
        pFile->Release();
    }
    pLink->Release();
    CoUninitialize();
    return ok;
}

static std::wstring ShellFolder(int csidl)
{
    wchar_t buf[MAX_PATH * 2] = {0};
    if(SHGetFolderPathW(nullptr, csidl, nullptr, SHGFP_TYPE_CURRENT, buf) != S_OK)
        return std::wstring();
    return std::wstring(buf);
}

// ---------------- 注册表 ----------------
static void SetRegStr(HKEY hKey, const wchar_t* name, const std::wstring& value)
{
    RegSetValueExW(hKey, name, 0, REG_SZ,
                   (const BYTE*)value.c_str(),
                   (DWORD)((value.size() + 1) * sizeof(wchar_t)));
}

static void WriteUninstallEntry(const std::wstring& dir)
{
    HKEY hKey = nullptr;
    if(RegCreateKeyExW(REG_ROOT, UNINST_KEY, 0, nullptr, REG_OPTION_NON_VOLATILE,
                       KEY_WRITE, nullptr, &hKey, nullptr) != ERROR_SUCCESS)
        return;
    SetRegStr(hKey, L"DisplayName", APP_NAME);
    SetRegStr(hKey, L"DisplayVersion", APP_VERSION);
    SetRegStr(hKey, L"Publisher", APP_NAME);
    SetRegStr(hKey, L"InstallLocation", dir);
    SetRegStr(hKey, L"DisplayIcon", dir + L"\\MuzimiPlay.exe");
    SetRegStr(hKey, L"UninstallString", L"\"" + dir + L"\\uninstall.exe\"");
    SetRegStr(hKey, L"QuietUninstallString", L"\"" + dir + L"\\uninstall.exe\" /S");
    DWORD one = 1, zero = 0;
    RegSetValueExW(hKey, L"NoModify", 0, REG_DWORD, (const BYTE*)&one, sizeof(one));
    RegSetValueExW(hKey, L"NoRepair", 0, REG_DWORD, (const BYTE*)&one, sizeof(one));
    RegSetValueExW(hKey, L"EstimatedSize", 0, REG_DWORD, (const BYTE*)&zero, sizeof(zero));
    RegCloseKey(hKey);
}

static void RemoveUninstallEntry()
{
    RegDeleteKeyW(REG_ROOT, UNINST_KEY);
}

static bool ReadInstallDirFromReg(std::wstring& out)
{
    HKEY hKey = nullptr;
    if(RegOpenKeyExW(REG_ROOT, UNINST_KEY, 0, KEY_READ, &hKey) != ERROR_SUCCESS)
        return false;
    wchar_t buf[MAX_PATH * 2] = {0};
    DWORD type = 0, size = sizeof(buf);
    bool ok = (RegQueryValueExW(hKey, L"InstallLocation", nullptr, &type,
                                (LPBYTE)buf, &size) == ERROR_SUCCESS) && type == REG_SZ;
    RegCloseKey(hKey);
    if(ok) out = buf;
    return ok && !out.empty();
}

// ---------------- 安装核心 ----------------
static bool ExtractPayload(const std::wstring& destDir, HWND hwndProgress)
{
    std::wstring self = GetSelfPath();
    FILE* fp = _wfopen(self.c_str(), L"rb");
    if(!fp) { gError = "无法打开安装程序自身"; return false; }

    if(_fseeki64(fp, -20, SEEK_END) != 0) { fclose(fp); gError = "安装包已损坏"; return false; }
    char magic[4] = {0};
    uint64_t payloadSize = 0, stubSize = 0;
    if(fread(magic, 1, 4, fp) != 4 || memcmp(magic, "MZPE", 4) != 0)
    { fclose(fp); gError = "未找到安装数据（请使用完整的安装包）"; return false; }
    if(fread(&payloadSize, 8, 1, fp) != 1 || fread(&stubSize, 8, 1, fp) != 1)
    { fclose(fp); gError = "安装包已损坏"; return false; }

    if(_fseeki64(fp, (int64_t)stubSize, SEEK_SET) != 0)
    { fclose(fp); gError = "安装包已损坏"; return false; }

    int64_t payloadStart = (int64_t)stubSize;

    char hmagic[4] = {0};
    uint32_t version = 0, fileCount = 0;
    if(fread(hmagic, 1, 4, fp) != 4 || memcmp(hmagic, "MZPK", 4) != 0)
    { fclose(fp); gError = "安装数据格式错误"; return false; }
    if(fread(&version, 4, 1, fp) != 1 || fread(&fileCount, 4, 1, fp) != 1)
    { fclose(fp); gError = "安装数据格式错误"; return false; }

    EnsureDir(destDir);

    for(uint32_t i = 0; i < fileCount; ++i)
    {
        uint32_t pathLen = 0;
        if(fread(&pathLen, 4, 1, fp) != 1 || pathLen == 0 || pathLen > 4096)
        { fclose(fp); gError = "安装数据格式错误"; return false; }
        std::string pathUtf8(pathLen, '\0');
        if(fread(&pathUtf8[0], 1, pathLen, fp) != pathLen)
        { fclose(fp); gError = "安装数据格式错误"; return false; }

        uint64_t origSize = 0, compSize = 0;
        uint32_t method = 0;
        if(fread(&origSize, 8, 1, fp) != 1 || fread(&compSize, 8, 1, fp) != 1 ||
           fread(&method, 4, 1, fp) != 1)
        { fclose(fp); gError = "安装数据格式错误"; return false; }

        std::wstring rel = Utf8ToWide(pathUtf8);
        for(auto& c : rel) if(c == L'/') c = L'\\';
        std::wstring full = destDir + L"\\" + rel;

        EnsureDir(ParentDir(full));

        HANDLE hOut = CreateFileW(full.c_str(), GENERIC_WRITE, 0, nullptr,
                                  CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
        if(hOut == INVALID_HANDLE_VALUE)
        {
            // 目标被占用（常见：程序正在运行）
            gError = "无法写入文件：" + std::string(pathUtf8.begin(), pathUtf8.end())
                   + "（请先关闭正在运行的 MuzimiPlay）";
            fclose(fp);
            return false;
        }

        bool ok = (method == 0) ? CopyFileRangeTo(fp, compSize, hOut)
                                : InflateToFile(fp, compSize, origSize, hOut);
        CloseHandle(hOut);
        if(!ok)
        {
            if(gError.empty()) gError = "写入文件失败";
            fclose(fp);
            return false;
        }

        if(hwndProgress)
        {
            int64_t pos = _ftelli64(fp);
            int pct = (int)((pos - payloadStart) * 1000 / std::max<int64_t>(1, payloadSize));
            pct = std::max(0, std::min(1000, pct));
            PostMessageW(hwndProgress, WM_PROGRESS, (WPARAM)pct, (LPARAM)0);
        }
    }

    fclose(fp);
    return true;
}

// ---------------- 安装流程（后台线程） ----------------
static DWORD WINAPI InstallThread(LPVOID param)
{
    HWND hwnd = (HWND)param;
    std::wstring dir = gInstallDir;

    // 1. 解包
    if(!ExtractPayload(dir, hwnd))
    {
        PostMessageW(hwnd, WM_INSTALL_FAIL, 0, 0);
        return 1;
    }

    // 2. 生成卸载程序：只复制 stub 部分（不含安装数据）
    {
        std::wstring self = GetSelfPath();
        FILE* src = _wfopen(self.c_str(), L"rb");
        if(src)
        {
            if(_fseeki64(src, -20, SEEK_END) == 0)
            {
                char magic[4] = {0};
                uint64_t payloadSize = 0, stubSize = 0;
                if(fread(magic, 1, 4, src) == 4 && memcmp(magic, "MZPE", 4) == 0 &&
                   fread(&payloadSize, 8, 1, src) == 1 && fread(&stubSize, 8, 1, src) == 1)
                {
                    _fseeki64(src, 0, SEEK_SET);
                    HANDLE hOut = CreateFileW((dir + L"\\uninstall.exe").c_str(), GENERIC_WRITE, 0,
                                              nullptr, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
                    if(hOut != INVALID_HANDLE_VALUE)
                    {
                        CopyFileRangeTo(src, stubSize, hOut);
                        CloseHandle(hOut);
                    }
                }
            }
            fclose(src);
        }
    }

    // 3. 快捷方式
    std::wstring exe = dir + L"\\MuzimiPlay.exe";
    std::wstring desktop = ShellFolder(CSIDL_DESKTOPDIRECTORY);
    if(!desktop.empty())
        CreateShortcut(exe, desktop + L"\\MuzimiPlay.lnk", dir, L"MuzimiPlay 播放器");

    std::wstring programs = ShellFolder(CSIDL_PROGRAMS);
    if(!programs.empty())
    {
        std::wstring menuDir = programs + L"\\MuzimiPlay";
        EnsureDir(menuDir);
        CreateShortcut(exe, menuDir + L"\\MuzimiPlay.lnk", dir, L"MuzimiPlay 播放器");
        CreateShortcut(dir + L"\\uninstall.exe", menuDir + L"\\卸载 MuzimiPlay.lnk",
                       dir, L"卸载 MuzimiPlay");
    }

    // 4. 注册表卸载项
    WriteUninstallEntry(dir);

    PostMessageW(hwnd, WM_INSTALL_DONE, 0, 0);
    return 0;
}

// ---------------- 卸载 ----------------
static void DeleteShortcuts()
{
    std::wstring desktop = ShellFolder(CSIDL_DESKTOPDIRECTORY);
    if(!desktop.empty()) DeleteFileW((desktop + L"\\MuzimiPlay.lnk").c_str());
    std::wstring programs = ShellFolder(CSIDL_PROGRAMS);
    if(!programs.empty())
    {
        std::wstring menuDir = programs + L"\\MuzimiPlay";
        DeleteFileW((menuDir + L"\\MuzimiPlay.lnk").c_str());
        DeleteFileW((menuDir + L"\\卸载 MuzimiPlay.lnk").c_str());
        RemoveDirectoryW(menuDir.c_str());
    }
}

// 递归删除目录（不依赖 cmd.exe，避免被安全策略拦截）
static bool DeleteTree(const std::wstring& dir)
{
    std::wstring pattern = dir + L"\\*";
    WIN32_FIND_DATAW fd;
    HANDLE h = FindFirstFileW(pattern.c_str(), &fd);
    if(h != INVALID_HANDLE_VALUE)
    {
        do
        {
            std::wstring name = fd.cFileName;
            if(name == L"." || name == L"..") continue;
            std::wstring full = dir + L"\\" + name;
            if(fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY)
            {
                DeleteTree(full);
            }
            else
            {
                if(fd.dwFileAttributes & FILE_ATTRIBUTE_READONLY)
                    SetFileAttributesW(full.c_str(), FILE_ATTRIBUTE_NORMAL);
                DeleteFileW(full.c_str());
            }
        } while(FindNextFileW(h, &fd));
        FindClose(h);
    }
    SetFileAttributesW(dir.c_str(), FILE_ATTRIBUTE_NORMAL);
    if(!RemoveDirectoryW(dir.c_str()))
    {
        // 目录里还残留被占用的文件，返回失败让调用方重试
        WIN32_FIND_DATAW fd2;
        HANDLE h2 = FindFirstFileW(pattern.c_str(), &fd2);
        bool empty = (h2 == INVALID_HANDLE_VALUE);
        if(h2 != INVALID_HANDLE_VALUE) FindClose(h2);
        return empty;
    }
    return true;
}

// 复制自身到临时目录后以 /cleanup 方式执行删除，避免自占用
static int RunUninstall(bool silent)
{
    std::wstring dir;
    if(!ReadInstallDirFromReg(dir))
    {
        std::wstring self = GetSelfPath();
        dir = ParentDir(self);
    }

    if(!silent)
    {
        std::wstring msg = L"确定要卸载 MuzimiPlay 吗？\n\n将删除以下目录及快捷方式：\n" + dir;
        if(MessageBoxW(nullptr, msg.c_str(), L"卸载 MuzimiPlay",
                       MB_ICONQUESTION | MB_YESNO | MB_SETFOREGROUND) != IDYES)
            return 0;
    }

    DeleteShortcuts();
    RemoveUninstallEntry();

    wchar_t tmp[MAX_PATH * 2] = {0};
    GetTempPathW(MAX_PATH * 2, tmp);
    wchar_t tmpFile[MAX_PATH * 2] = {0};
    GetTempFileNameW(tmp, L"mzu", 0, tmpFile);
    std::wstring target = std::wstring(tmpFile) + L".exe";

    std::wstring self = GetSelfPath();
    if(!CopyFileW(self.c_str(), target.c_str(), FALSE))
    {
        // 兜底：无法复制自身时直接尝试删除（自身可能占用而失败）
        for(int i = 0; i < 5; ++i)
        {
            if(DeleteTree(dir)) break;
            Sleep(500);
        }
        if(!silent) MessageBoxW(nullptr, L"卸载已完成。", L"卸载 MuzimiPlay", MB_ICONINFORMATION);
        return 0;
    }

    std::wstring cmdLine = L"\"" + target + L"\" /cleanup \"" + dir + L"\"";
    STARTUPINFOW si; memset(&si, 0, sizeof(si)); si.cb = sizeof(si);
    PROCESS_INFORMATION pi; memset(&pi, 0, sizeof(pi));
    if(CreateProcessW(nullptr, (LPWSTR)cmdLine.c_str(), nullptr, nullptr, FALSE,
                      CREATE_NO_WINDOW, nullptr, nullptr, &si, &pi))
    { CloseHandle(pi.hProcess); CloseHandle(pi.hThread); }
    return 0;
}

static int RunCleanup(const std::wstring& dir)
{
    // 等原卸载进程彻底退出，释放对安装目录内文件的占用
    Sleep(1500);
    for(int i = 0; i < 20; ++i)
    {
        if(DeleteTree(dir)) return 0;
        Sleep(500);
    }
    return 1;
}

// ---------------- 对话框 ----------------
static void SetStatus(HWND hwnd, const wchar_t* text)
{
    SetDlgItemTextW(hwnd, IDC_STATUS, text);
}

static INT_PTR CALLBACK SetupDlgProc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp)
{
    switch(msg)
    {
    case WM_INITDIALOG:
    {
        gDlg = hwnd;
        // rc 文件用 ASCII 占位（windres 不接受中文字符串），这里统一覆盖成中文
        SetWindowTextW(hwnd, L"MuzimiPlay 安装程序");
        SetDlgItemTextW(hwnd, IDC_TITLE, L"MuzimiPlay 播放器");
        SetDlgItemTextW(hwnd, IDC_PATHLABEL, L"安装位置：");
        SetDlgItemTextW(hwnd, IDC_BROWSE, L"浏览…");
        SetDlgItemTextW(hwnd, IDC_LAUNCH, L"安装完成后启动 MuzimiPlay");
        SetDlgItemTextW(hwnd, IDOK, L"安装");
        SetDlgItemTextW(hwnd, IDCANCEL, L"取消");

        SendDlgItemMessageW(hwnd, IDC_PROGRESS, PBM_SETRANGE32, 0, 1000);
        SendDlgItemMessageW(hwnd, IDC_PROGRESS, PBM_SETPOS, 0, 0);
        CheckDlgButton(hwnd, IDC_LAUNCH, BST_CHECKED);

        wchar_t localApp[MAX_PATH * 2] = {0};
        GetEnvironmentVariableW(L"LOCALAPPDATA", localApp, MAX_PATH * 2);
        std::wstring def = std::wstring(localApp) + L"\\MuzimiPlay";
        gInstallDir = def;
        SetDlgItemTextW(hwnd, IDC_PATH, def.c_str());
        SetStatus(hwnd, L"准备安装");
        return TRUE;
    }
    case WM_COMMAND:
        switch(LOWORD(wp))
        {
        case IDC_BROWSE:
        {
            BROWSEINFOW bi;
            memset(&bi, 0, sizeof(bi));
            bi.hwndOwner = hwnd;
            bi.lpszTitle = L"选择安装位置";
            bi.ulFlags = BIF_RETURNONLYFSDIRS | BIF_NEWDIALOGSTYLE;
            LPITEMIDLIST pidl = SHBrowseForFolderW(&bi);
            if(pidl)
            {
                wchar_t path[MAX_PATH * 2] = {0};
                if(SHGetPathFromIDListW(pidl, path))
                {
                    std::wstring p = path;
                    if(p.size() < 3 || p.substr(p.size() - 10) != L"\\MuzimiPlay")
                        p += L"\\MuzimiPlay";
                    SetDlgItemTextW(hwnd, IDC_PATH, p.c_str());
                }
                CoTaskMemFree(pidl);
            }
            return TRUE;
        }
        case IDOK:
        {
            if(gRunning) return TRUE;
            wchar_t path[MAX_PATH * 2] = {0};
            GetDlgItemTextW(hwnd, IDC_PATH, path, MAX_PATH * 2);
            std::wstring p = path;
            while(!p.empty() && (p.back() == L'\\' || p.back() == L' ')) p.pop_back();
            if(p.size() < 3)
            {
                MessageBoxW(hwnd, L"请选择有效的安装位置。", L"安装", MB_ICONWARNING);
                return TRUE;
            }
            gInstallDir = p;
            gLaunchAfter = (IsDlgButtonChecked(hwnd, IDC_LAUNCH) == BST_CHECKED);
            gRunning = true;
            EnableWindow(GetDlgItem(hwnd, IDOK), FALSE);
            EnableWindow(GetDlgItem(hwnd, IDC_BROWSE), FALSE);
            EnableWindow(GetDlgItem(hwnd, IDC_PATH), FALSE);
            EnableWindow(GetDlgItem(hwnd, IDCANCEL), FALSE);
            SetStatus(hwnd, L"正在安装，请稍候…");
            CreateThread(nullptr, 0, InstallThread, hwnd, 0, nullptr);
            return TRUE;
        }
        case IDCANCEL:
            if(gRunning) return TRUE;
            EndDialog(hwnd, 0);
            return TRUE;
        }
        break;

    case WM_PROGRESS:
        SendDlgItemMessageW(hwnd, IDC_PROGRESS, PBM_SETPOS, (int)wp, 0);
        return TRUE;

    case WM_INSTALL_DONE:
    {
        SendDlgItemMessageW(hwnd, IDC_PROGRESS, PBM_SETPOS, 1000, 0);
        SetStatus(hwnd, L"安装完成");
        gRunning = false;
        if(gLaunchAfter)
        {
            ShellExecuteW(nullptr, L"open",
                          (gInstallDir + L"\\MuzimiPlay.exe").c_str(),
                          nullptr, gInstallDir.c_str(), SW_SHOWNORMAL);
        }
        MessageBoxW(hwnd, (L"MuzimiPlay 已安装到：\n" + gInstallDir).c_str(),
                    L"安装完成", MB_ICONINFORMATION);
        EndDialog(hwnd, 1);
        return TRUE;
    }
    case WM_INSTALL_FAIL:
    {
        gRunning = false;
        EnableWindow(GetDlgItem(hwnd, IDOK), TRUE);
        EnableWindow(GetDlgItem(hwnd, IDC_BROWSE), TRUE);
        EnableWindow(GetDlgItem(hwnd, IDC_PATH), TRUE);
        EnableWindow(GetDlgItem(hwnd, IDCANCEL), TRUE);
        SetStatus(hwnd, L"安装失败");
        std::wstring msg = L"安装失败：\n" + Utf8ToWide(gError);
        MessageBoxW(hwnd, msg.c_str(), L"安装失败", MB_ICONERROR);
        return TRUE;
    }
    case WM_CLOSE:
        if(gRunning) return TRUE;
        EndDialog(hwnd, 0);
        return TRUE;
    }
    return FALSE;
}

// ---------------- 入口 ----------------
int WINAPI wWinMain(HINSTANCE hInstance, HINSTANCE, PWSTR, int)
{
    gInst = hInstance;
    INITCOMMONCONTROLSEX icc;
    icc.dwSize = sizeof(icc);
    icc.dwICC = ICC_PROGRESS_CLASS | ICC_STANDARD_CLASSES;
    InitCommonControlsEx(&icc);

    std::wstring args = GetCommandLineW();
    std::vector<std::wstring> argv;
    {
        int argc = 0;
        LPWSTR* list = CommandLineToArgvW(args.c_str(), &argc);
        if(list)
        {
            for(int i = 1; i < argc; ++i) argv.push_back(list[i]);
            LocalFree(list);
        }
    }

    std::wstring dirArg;
    bool wantUninstall = false;
    bool forceInstall = false;
    for(const auto& a : argv)
    {
        if(a == L"/S" || a == L"-S" || a == L"/silent") gSilent = true;
        else if(a.rfind(L"/D=", 0) == 0) dirArg = a.substr(3);
        else if(a.rfind(L"/d=", 0) == 0) dirArg = a.substr(3);
        else if(a == L"/uninstall" || a == L"-uninstall" || a == L"/U") wantUninstall = true;
        else if(a == L"/install") forceInstall = true;
    }

    for(size_t i = 0; i < argv.size(); ++i)
    {
        if(argv[i] == L"/cleanup" && i + 1 < argv.size())
            return RunCleanup(argv[i + 1]);
    }

    // 名为 uninstall.exe 的副本默认就是卸载器（双击即可卸载），除非显式 /install
    {
        std::wstring self = GetSelfPath();
        size_t p = self.find_last_of(L'\\');
        std::wstring name = (p == std::wstring::npos) ? self : self.substr(p + 1);
        for(auto& c : name) if(c >= L'A' && c <= L'Z') c = c - L'A' + L'a';
        if(name == L"uninstall.exe" && !forceInstall) wantUninstall = true;
    }

    if(wantUninstall)
        return RunUninstall(gSilent);

    if(gSilent)
    {
        if(dirArg.empty())
        {
            wchar_t localApp[MAX_PATH * 2] = {0};
            GetEnvironmentVariableW(L"LOCALAPPDATA", localApp, MAX_PATH * 2);
            dirArg = std::wstring(localApp) + L"\\MuzimiPlay";
        }
        gInstallDir = dirArg;
        gLaunchAfter = false;
        HANDLE hThread = CreateThread(nullptr, 0, InstallThread, nullptr, 0, nullptr);
        if(hThread) { WaitForSingleObject(hThread, INFINITE); CloseHandle(hThread); }
        return gError.empty() ? 0 : 1;
    }

    DialogBoxParamW(hInstance, MAKEINTRESOURCEW(IDD_SETUP), nullptr, SetupDlgProc, 0);
    return 0;
}
