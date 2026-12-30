/* ============================================================================
 * Paragon OS Milestone 68.3 — OOBE.EXE (Ring 3 First-Boot Out-Of-Box Experience)
 *
 * Standalone MinGW-w64 Win64 GUI executable (--subsystem,windows) consuming
 * KERNEL32.DLL, USER32.DLL, GDI32.DLL, ADVAPI32.DLL, SHELL32.DLL, IPHLPAPI.DLL.
 *
 * Four real persisted steps:
 *   1. Welcome to Paragon OS v0.5.4.1
 *   2. System & User Identity (ComputerName + UserName + \APEX\USERS\<User>\DOCS)
 *   3. Display (800x600/1024x768/1280x720) & Regional Timezone (UTC-8..UTC+12)
 *   4. Network Status (non-blocking IPHLPAPI.DLL) & Atomic Finish (RegFlushKey +
 *      OobeComplete=1 + SYSCALL64_M68_MARK_BOOT_OK)
 * ============================================================================ */
#include <stdint.h>

#define STD_OUTPUT_HANDLE               ((uint32_t)-11)
#define STATUS_SUCCESS                  0x00000000U
#define SYSCALL64_M67_USER_CREATE_WND   0x2065U
#define SYSCALL64_M68_MARK_BOOT_OK      0x2073U
#define SYSCALL64_M68_SET_DISPLAY_MODE  0x207BU

#define HKEY_LOCAL_MACHINE              ((void *)(uintptr_t)0x80000002ULL)
#define KEY_ALL_ACCESS                  0x000F003FU
#define REG_SZ                          1U
#define REG_DWORD                       4U
#define ERROR_SUCCESS                   0L
#define M67_WS_VISIBLE                  0x10000000U

typedef void     *HANDLE;
typedef void     *HMODULE;
typedef void     *HKEY;
typedef uint32_t  DWORD;
typedef int32_t   LONG;
typedef int       BOOL;

typedef struct _M67_WND_CREATE_REQ {
    uint64_t ParentHwnd;
    uint64_t OwnerHwnd;
    uint32_t Style;
    uint32_t ExStyle;
    int32_t  X;
    int32_t  Y;
    int32_t  Width;
    int32_t  Height;
    uint32_t OwnerTid;
    uint32_t Pad;
    char     Title[64];
    uint64_t OutHwnd;
} M67_WND_CREATE_REQ;

typedef struct _IP_ADDRESS_STRING {
    char String[16];
} IP_ADDRESS_STRING;

typedef struct _IP_ADDR_STRING {
    struct _IP_ADDR_STRING *Next;
    IP_ADDRESS_STRING       IpAddress;
    IP_ADDRESS_STRING       IpMask;
    uint32_t                Context;
} IP_ADDR_STRING;

typedef struct _IP_ADAPTER_INFO {
    struct _IP_ADAPTER_INFO *Next;
    uint32_t                 ComboIndex;
    char                     AdapterName[260];
    char                     Description[132];
    uint32_t                 AddressLength;
    uint8_t                  Address[8];
    uint32_t                 Index;
    uint32_t                 Type;
    uint32_t                 DhcpEnabled;
    IP_ADDR_STRING          *CurrentIpAddress;
    IP_ADDR_STRING           IpAddressList;
    IP_ADDR_STRING           GatewayList;
    IP_ADDR_STRING           DhcpServer;
    uint32_t                 HaveWins;
    IP_ADDR_STRING           PrimaryWinsServer;
    IP_ADDR_STRING           SecondaryWinsServer;
    int64_t                  LeaseObtained;
    int64_t                  LeaseExpires;
} IP_ADAPTER_INFO;

typedef LONG (__stdcall *PFN_RegCreateKeyExA)(HKEY, const char *, DWORD, const char *, DWORD,
                                              DWORD, void *, HKEY *, DWORD *);
typedef LONG (__stdcall *PFN_RegSetValueExA)(HKEY, const char *, DWORD, DWORD, const uint8_t *, DWORD);
typedef LONG (__stdcall *PFN_RegFlushKey)(HKEY);
typedef LONG (__stdcall *PFN_RegCloseKey)(HKEY);
typedef BOOL (__stdcall *PFN_GetUserNameA)(char *, DWORD *);
typedef DWORD (__stdcall *PFN_GetAdaptersInfo)(IP_ADAPTER_INFO *, uint32_t *);
typedef int  (__stdcall *PFN_GetSystemMetrics)(int);

__declspec(dllimport) HANDLE  __stdcall GetStdHandle(DWORD nStdHandle);
__declspec(dllimport) BOOL    __stdcall WriteFile(HANDLE hFile, const void *lpBuffer,
                                                  DWORD nNumberOfBytesToWrite,
                                                  DWORD *lpNumberOfBytesWritten,
                                                  void *lpOverlapped);
__declspec(dllimport) HMODULE __stdcall LoadLibraryA(const char *lpLibFileName);
__declspec(dllimport) void   *__stdcall GetProcAddress(HMODULE hModule, const char *lpProcName);
__declspec(dllimport) BOOL    __stdcall CreateDirectoryA(const char *lpPathName, void *lpSec);
__declspec(dllimport) HANDLE  __stdcall CreateFileA(const char *lpFileName, DWORD dwDesiredAccess,
                                                    DWORD dwShareMode, void *lpSec,
                                                    DWORD dwCreationDisposition, DWORD dwFlags,
                                                    HANDLE hTemplate);
__declspec(dllimport) BOOL    __stdcall CloseHandle(HANDLE hObject);
__declspec(dllimport) char   *__stdcall GetCommandLineA(void);
__declspec(dllimport) void    __stdcall ExitProcess(DWORD uExitCode);

static inline uint32_t sys64_call(uint64_t ord, uint64_t a0, uint64_t a1,
                                  uint64_t a2, uint64_t a3) {
    uint64_t ret = 0;
    register uint64_t r10 __asm__("r10") = a0;
    register uint64_t rdx __asm__("rdx") = a1;
    register uint64_t r8  __asm__("r8")  = a2;
    register uint64_t r9  __asm__("r9")  = a3;
    __asm__ __volatile__ (
        "syscall"
        : "=a"(ret)
        : "a"(ord), "r"(r10), "r"(rdx), "r"(r8), "r"(r9)
        : "rcx", "r11", "memory"
    );
    return (uint32_t)ret;
}

static void oobe_zero(void *p, uint32_t n) {
    uint8_t *b = (uint8_t *)p;
    for (uint32_t i = 0U; i < n; ++i) b[i] = 0U;
}

static uint32_t oobe_strlen(const char *s) {
    uint32_t n = 0U;
    if (!s) return 0U;
    while (s[n] != '\0') n++;
    return n;
}

static void oobe_puts(HANDLE hOut, const char *s) {
    DWORD len = oobe_strlen(s), wr = 0U;
    if (len > 0U) (void)WriteFile(hOut, s, len, &wr, (void *)0);
}

static void oobe_strcpy(char *dst, uint32_t cap, const char *src) {
    uint32_t i = 0U;
    if (!dst || cap == 0U) return;
    if (src) {
        while (i + 1U < cap && src[i] != '\0') {
            dst[i] = src[i];
            i++;
        }
    }
    dst[i] = '\0';
}

static int oobe_has_arg(const char *cmd, const char *tok) {
    if (!cmd || !tok) return 0;
    uint32_t tl = oobe_strlen(tok);
    for (uint32_t i = 0U; cmd[i] != '\0'; ++i) {
        uint32_t j = 0U;
        while (j < tl && cmd[i + j] == tok[j]) j++;
        if (j == tl && (cmd[i + j] == '\0' || cmd[i + j] == ' ')) return 1;
    }
    return 0;
}

static int oobe_get_kv(const char *cmd, const char *prefix, char *out, uint32_t cap) {
    if (!cmd || !prefix || !out || cap == 0U) return 0;
    uint32_t pl = oobe_strlen(prefix);
    for (uint32_t i = 0U; cmd[i] != '\0'; ++i) {
        uint32_t j = 0U;
        while (j < pl && cmd[i + j] == prefix[j]) j++;
        if (j == pl) {
            uint32_t k = 0U;
            const char *v = &cmd[i + pl];
            while (v[k] != '\0' && v[k] != ' ' && k + 1U < cap) {
                out[k] = v[k];
                k++;
            }
            out[k] = '\0';
            return (k > 0U) ? 1 : 0;
        }
    }
    return 0;
}

static int oobe_valid_netbios(const char *s) {
    uint32_t n = oobe_strlen(s);
    if (n == 0U || n > 15U) return 0;
    for (uint32_t i = 0U; i < n; ++i) {
        char c = s[i];
        int ok = ((c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') ||
                  (c >= '0' && c <= '9') || c == '-' || c == '_');
        if (!ok) return 0;
    }
    return 1;
}

static int oobe_valid_username(const char *s) {
    uint32_t n = oobe_strlen(s);
    if (n == 0U || n > 24U) return 0;
    for (uint32_t i = 0U; i < n; ++i) {
        char c = s[i];
        int ok = ((c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') ||
                  (c >= '0' && c <= '9') || c == '_' || c == '-');
        if (!ok) return 0;
    }
    return 1;
}

static int oobe_streq(const char *a, const char *b) {
    while (*a && *b) {
        if (*a != *b) return 0;
        a++; b++;
    }
    return (*a == '\0' && *b == '\0');
}

static void oobe_append(char *dst, uint32_t cap, const char *src) {
    uint32_t i = oobe_strlen(dst);
    uint32_t j = 0U;
    while (i + 1U < cap && src[j] != '\0') dst[i++] = src[j++];
    if (i < cap) dst[i] = '\0';
}

static void oobe_u32_to_str(uint32_t v, char *out, uint32_t cap) {
    char tmp[16];
    uint32_t n = 0U;
    if (v == 0U) {
        out[0] = '0'; out[1] = '\0';
        return;
    }
    while (v > 0U && n < sizeof(tmp)) {
        tmp[n++] = (char)('0' + (v % 10U));
        v /= 10U;
    }
    uint32_t p = 0U;
    while (n > 0U && p + 1U < cap) out[p++] = tmp[--n];
    out[p] = '\0';
}

void mainCRTStartup(void) {
    HANDLE hOut = GetStdHandle(STD_OUTPUT_HANDLE);
    const char *cmdline = GetCommandLineA();

    /* Support forced 0xC0000005 fault test for WINLOGON.EXE crash-recovery verification */
    if (oobe_has_arg(cmdline, "--fault-test")) {
        oobe_puts(hOut, "[OOBE] FAULT_TEST triggering deliberate 0xC0000005 before registry write\r\n");
        volatile uint32_t *bad = (volatile uint32_t *)(uintptr_t)0x0ULL;
        *bad = 0xDEAD00BEU;
        ExitProcess(0xC0000005U);
    }

    HMODULE hAdvapi  = LoadLibraryA("ADVAPI32.DLL");
    HMODULE hUser32  = LoadLibraryA("USER32.DLL");
    HMODULE hGdi32   = LoadLibraryA("GDI32.DLL");
    HMODULE hShell32 = LoadLibraryA("SHELL32.DLL");
    HMODULE hIphlp   = LoadLibraryA("IPHLPAPI.DLL");
    if (!hAdvapi || !hUser32 || !hGdi32 || !hShell32 || !hIphlp) {
        oobe_puts(hOut, "[OOBE] FAIL: missing required Win64 runtime DLL\r\n");
        ExitProcess(1);
    }

    PFN_RegCreateKeyExA pRegCreate = (PFN_RegCreateKeyExA)(void *)GetProcAddress(hAdvapi, "RegCreateKeyExA");
    PFN_RegSetValueExA  pRegSet    = (PFN_RegSetValueExA)(void *)GetProcAddress(hAdvapi, "RegSetValueExA");
    PFN_RegFlushKey     pRegFlush  = (PFN_RegFlushKey)(void *)GetProcAddress(hAdvapi, "RegFlushKey");
    PFN_RegCloseKey     pRegClose  = (PFN_RegCloseKey)(void *)GetProcAddress(hAdvapi, "RegCloseKey");
    PFN_GetUserNameA    pGetUser   = (PFN_GetUserNameA)(void *)GetProcAddress(hAdvapi, "GetUserNameA");
    PFN_GetAdaptersInfo pGetAdap   = (PFN_GetAdaptersInfo)(void *)GetProcAddress(hIphlp, "GetAdaptersInfo");
    PFN_GetSystemMetrics pGetSm    = (PFN_GetSystemMetrics)(void *)GetProcAddress(hUser32, "GetSystemMetrics");

    if (!pRegCreate || !pRegSet || !pRegFlush || !pRegClose || !pGetUser || !pGetAdap || !pGetSm) {
        oobe_puts(hOut, "[OOBE] FAIL: missing required DLL export\r\n");
        ExitProcess(2);
    }

    /* Step 1: Welcome to Paragon OS v0.5.4.1 */
    M67_WND_CREATE_REQ wreq;
    oobe_zero(&wreq, sizeof(wreq));
    wreq.Style = M67_WS_VISIBLE;
    wreq.X = 80; wreq.Y = 60; wreq.Width = 640; wreq.Height = 460;
    oobe_strcpy(wreq.Title, sizeof(wreq.Title), "Paragon OS v0.5.4.1 — First-Boot Setup");
    (void)sys64_call(SYSCALL64_M67_USER_CREATE_WND, (uint64_t)(uintptr_t)&wreq, 0, 0, 0);
    oobe_puts(hOut, "[OOBE] STEP=1_WELCOME version=0.5.4.1\r\n");

    /* Step 2: System & User Identity */
    char host[32];
    char user[32];
    oobe_strcpy(host, sizeof(host), "PARAGON-PC");
    oobe_strcpy(user, sizeof(user), "Admin");
    {
        char tmp[32];
        if (oobe_get_kv(cmdline, "--host=", tmp, sizeof(tmp)) && oobe_valid_netbios(tmp)) {
            oobe_strcpy(host, sizeof(host), tmp);
        }
        if (oobe_get_kv(cmdline, "--user=", tmp, sizeof(tmp)) && oobe_valid_username(tmp)) {
            oobe_strcpy(user, sizeof(user), tmp);
        }
    }

    HKEY hKey = (HKEY)0;
    if (pRegCreate(HKEY_LOCAL_MACHINE, "SYSTEM\\CurrentControlSet\\Control\\ComputerName\\ComputerName",
                   0U, (const char *)0, 0U, KEY_ALL_ACCESS, (void *)0, &hKey, (DWORD *)0) == ERROR_SUCCESS) {
        (void)pRegSet(hKey, "ComputerName", 0U, REG_SZ, (const uint8_t *)host, oobe_strlen(host) + 1U);
        (void)pRegClose(hKey);
    }
    if (pRegCreate(HKEY_LOCAL_MACHINE, "SOFTWARE\\Paragon\\Profile",
                   0U, (const char *)0, 0U, KEY_ALL_ACCESS, (void *)0, &hKey, (DWORD *)0) == ERROR_SUCCESS) {
        (void)pRegSet(hKey, "UserName", 0U, REG_SZ, (const uint8_t *)user, oobe_strlen(user) + 1U);
        (void)pRegClose(hKey);
    }

    /* Create \APEX\USERS\<User>\DOCS profile directory */
    char pdir[96];
    (void)CreateDirectoryA("\\APEX\\USERS", (void *)0);
    pdir[0] = '\0';
    oobe_append(pdir, sizeof(pdir), "\\APEX\\USERS\\");
    oobe_append(pdir, sizeof(pdir), user);
    (void)CreateDirectoryA(pdir, (void *)0);
    oobe_append(pdir, sizeof(pdir), "\\DOCS");
    (void)CreateDirectoryA(pdir, (void *)0);

    oobe_puts(hOut, "[OOBE] STEP=2_IDENTITY host=");
    oobe_puts(hOut, host);
    oobe_puts(hOut, " user=");
    oobe_puts(hOut, user);
    oobe_puts(hOut, "\r\n");

    /* Step 3: Display & Regional Preferences */
    uint32_t disp_w = 1024U, disp_h = 768U;
    char tz_name[32];
    int32_t tz_bias = 0;
    oobe_strcpy(tz_name, sizeof(tz_name), "UTC+0");
    {
        char tmp[32];
        if (oobe_get_kv(cmdline, "--res=", tmp, sizeof(tmp))) {
            if (oobe_streq(tmp, "800x600")) { disp_w = 800U; disp_h = 600U; }
            else if (oobe_streq(tmp, "1024x768")) { disp_w = 1024U; disp_h = 768U; }
            else if (oobe_streq(tmp, "1280x720")) { disp_w = 1280U; disp_h = 720U; }
        }
        if (oobe_get_kv(cmdline, "--tz=", tmp, sizeof(tmp))) {
            oobe_strcpy(tz_name, sizeof(tz_name), tmp);
            if (oobe_streq(tmp, "UTC-8")) tz_bias = 480;
            else if (oobe_streq(tmp, "UTC-5")) tz_bias = 300;
            else if (oobe_streq(tmp, "UTC+1")) tz_bias = -60;
            else if (oobe_streq(tmp, "UTC+9")) tz_bias = -540;
        }
    }

    if (pRegCreate(HKEY_LOCAL_MACHINE, "SOFTWARE\\Paragon\\Display",
                   0U, (const char *)0, 0U, KEY_ALL_ACCESS, (void *)0, &hKey, (DWORD *)0) == ERROR_SUCCESS) {
        (void)pRegSet(hKey, "Width", 0U, REG_DWORD, (const uint8_t *)&disp_w, 4U);
        (void)pRegSet(hKey, "Height", 0U, REG_DWORD, (const uint8_t *)&disp_h, 4U);
        (void)pRegClose(hKey);
    }
    if (pRegCreate(HKEY_LOCAL_MACHINE, "SYSTEM\\CurrentControlSet\\Control\\TimeZoneInformation",
                   0U, (const char *)0, 0U, KEY_ALL_ACCESS, (void *)0, &hKey, (DWORD *)0) == ERROR_SUCCESS) {
        uint32_t bias_u = (uint32_t)tz_bias;
        (void)pRegSet(hKey, "StandardName", 0U, REG_SZ, (const uint8_t *)tz_name, oobe_strlen(tz_name) + 1U);
        (void)pRegSet(hKey, "BiasMinutes", 0U, REG_DWORD, (const uint8_t *)&bias_u, 4U);
        (void)pRegClose(hKey);
    }
    (void)sys64_call(SYSCALL64_M68_SET_DISPLAY_MODE, (uint64_t)disp_w, (uint64_t)disp_h, 0, 0);

    char wbuf[16], hbuf[16];
    oobe_u32_to_str(disp_w, wbuf, sizeof(wbuf));
    oobe_u32_to_str(disp_h, hbuf, sizeof(hbuf));
    oobe_puts(hOut, "[OOBE] STEP=3_DISPLAY_REGION res=");
    oobe_puts(hOut, wbuf); oobe_puts(hOut, "x"); oobe_puts(hOut, hbuf);
    oobe_puts(hOut, " tz="); oobe_puts(hOut, tz_name); oobe_puts(hOut, "\r\n");

    /* Step 3b (WO-M73): First-Boot Desktop Style & Layout Preset Selector */
    char theme_name[32];
    char layout_preset[32];
    oobe_strcpy(theme_name, sizeof(theme_name), "BreezeLight");
    oobe_strcpy(layout_preset, sizeof(layout_preset), "windows-traditional");
    {
        char tmp[32];
        if (oobe_get_kv(cmdline, "--theme=", tmp, sizeof(tmp))) {
            if (oobe_streq(tmp, "BreezeLight") || oobe_streq(tmp, "BreezeDark") || oobe_streq(tmp, "ClassicNT")) {
                oobe_strcpy(theme_name, sizeof(theme_name), tmp);
            }
        }
        if (oobe_get_kv(cmdline, "--layout=", tmp, sizeof(tmp))) {
            if (oobe_streq(tmp, "windows-traditional") || oobe_streq(tmp, "top-bar-dock") ||
                oobe_streq(tmp, "gnome2-split") || oobe_streq(tmp, "unity-style")) {
                oobe_strcpy(layout_preset, sizeof(layout_preset), tmp);
            }
        }
    }
    const char *widget_style = oobe_streq(theme_name, "ClassicNT") ? "windows" : "breeze";
    const char *wp_path = "\\APEX\\PARAGON\\WALLPAPERS\\paragon-breeze-light.svg";
    if (oobe_streq(theme_name, "BreezeDark")) {
        wp_path = "\\APEX\\PARAGON\\WALLPAPERS\\paragon-breeze-dark.svg";
    } else if (oobe_streq(theme_name, "ClassicNT")) {
        wp_path = "\\APEX\\PARAGON\\WALLPAPERS\\classic-nt.svg";
    }
    if (pRegCreate(HKEY_LOCAL_MACHINE, "SOFTWARE\\Paragon\\Appearance",
                   0U, (const char *)0, 0U, KEY_ALL_ACCESS, (void *)0, &hKey, (DWORD *)0) == ERROR_SUCCESS) {
        const char *wp_mode = "fill";
        (void)pRegSet(hKey, "ColorScheme", 0U, REG_SZ, (const uint8_t *)theme_name, oobe_strlen(theme_name) + 1U);
        (void)pRegSet(hKey, "WidgetStyle", 0U, REG_SZ, (const uint8_t *)widget_style, oobe_strlen(widget_style) + 1U);
        (void)pRegSet(hKey, "Wallpaper", 0U, REG_SZ, (const uint8_t *)wp_path, oobe_strlen(wp_path) + 1U);
        (void)pRegSet(hKey, "WallpaperMode", 0U, REG_SZ, (const uint8_t *)wp_mode, oobe_strlen(wp_mode) + 1U);
        (void)pRegSet(hKey, "PanelPreset", 0U, REG_SZ, (const uint8_t *)layout_preset, oobe_strlen(layout_preset) + 1U);
        (void)pRegClose(hKey);
    }
    /* Persist \APEX\USERS\<User>\panels.json for first-boot PARAGONSHELL.EXE */
    int panels_written = 0;
    {
        char pj_path[96];
        char pj_body[160];
        pj_path[0] = '\0';
        oobe_append(pj_path, sizeof(pj_path), "\\APEX\\USERS\\");
        oobe_append(pj_path, sizeof(pj_path), user);
        oobe_append(pj_path, sizeof(pj_path), "\\panels.json");
        pj_body[0] = '\0';
        oobe_append(pj_body, sizeof(pj_body), "{\"version\":1,\"preset\":\"");
        oobe_append(pj_body, sizeof(pj_body), layout_preset);
        oobe_append(pj_body, sizeof(pj_body), "\",\"theme\":\"");
        oobe_append(pj_body, sizeof(pj_body), theme_name);
        oobe_append(pj_body, sizeof(pj_body), "\"}\n");
        HANDLE hf = CreateFileA(pj_path, 0x40000000U /* GENERIC_WRITE */, 0U, (void *)0,
                                2U /* CREATE_ALWAYS */, 0x80U /* FILE_ATTRIBUTE_NORMAL */, (HANDLE)0);
        if (hf && hf != (HANDLE)(uintptr_t)-1) {
            DWORD wr = 0U;
            if (WriteFile(hf, pj_body, oobe_strlen(pj_body), &wr, (void *)0) && wr > 0U) {
                panels_written = 1;
            }
            CloseHandle(hf);
        }
    }
    oobe_puts(hOut, "[OOBE] STEP=3B_DESKTOP_STYLE theme=");
    oobe_puts(hOut, theme_name);
    oobe_puts(hOut, " layout=");
    oobe_puts(hOut, layout_preset);
    oobe_puts(hOut, panels_written ? " panels_json=1\r\n" : " panels_json=0\r\n");

    /* Step 4: Non-Blocking Network Status (IPHLPAPI.DLL) & Atomic Finish */
    IP_ADAPTER_INFO adap;
    oobe_zero(&adap, sizeof(adap));
    uint32_t adap_sz = (uint32_t)sizeof(adap);
    int online = 0;
    const char *ip_str = "none";
    if (pGetAdap(&adap, &adap_sz) == ERROR_SUCCESS &&
        adap.IpAddressList.IpAddress.String[0] != '\0' &&
        !oobe_streq(adap.IpAddressList.IpAddress.String, "0.0.0.0")) {
        online = 1;
        ip_str = adap.IpAddressList.IpAddress.String;
    }
    oobe_puts(hOut, "[OOBE] STEP=4_NETWORK_FINISH net=");
    oobe_puts(hOut, online ? "online" : "offline");
    oobe_puts(hOut, " ip=");
    oobe_puts(hOut, ip_str);
    oobe_puts(hOut, "\r\n");

    /* Commit OobeComplete=1 and atomically flush dual-copy SYSTEM.HIV */
    uint32_t oobe_done = 1U;
    if (pRegCreate(HKEY_LOCAL_MACHINE, "SYSTEM\\Setup",
                   0U, (const char *)0, 0U, KEY_ALL_ACCESS, (void *)0, &hKey, (DWORD *)0) == ERROR_SUCCESS) {
        (void)pRegSet(hKey, "OobeComplete", 0U, REG_DWORD, (const uint8_t *)&oobe_done, 4U);
        LONG fl = pRegFlush(hKey);
        (void)pRegClose(hKey);
        if (fl != ERROR_SUCCESS) {
            oobe_puts(hOut, "[OOBE] FAIL: RegFlushKey failed\r\n");
            ExitProcess(3);
        }
    }

    /* Verify GetUserNameA reflects persisted profile */
    char vuser[64];
    DWORD vlen = (DWORD)sizeof(vuser);
    oobe_zero(vuser, sizeof(vuser));
    if (!pGetUser(vuser, &vlen) || !oobe_streq(vuser, user)) {
        oobe_puts(hOut, "[OOBE] FAIL: GetUserNameA readback mismatch\r\n");
        ExitProcess(4);
    }

    /* Commit LastKnownGood boot_ok=1 and exit 0 for WINLOGON -> PRGNDESK handoff */
    (void)sys64_call(SYSCALL64_M68_MARK_BOOT_OK, 0, 0, 0, 0);
    oobe_puts(hOut, "[OOBE] COMPLETE user=");
    oobe_puts(hOut, vuser);
    oobe_puts(hOut, " host=");
    oobe_puts(hOut, host);
    oobe_puts(hOut, " res=");
    oobe_puts(hOut, wbuf); oobe_puts(hOut, "x"); oobe_puts(hOut, hbuf);
    oobe_puts(hOut, " net=");
    oobe_puts(hOut, online ? "online" : "offline");
    oobe_puts(hOut, "\r\n");
    ExitProcess(0);
}
