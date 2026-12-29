/* ============================================================================
 * Paragon OS Milestone 68 / 68.3 / 71 — WINLOGON.EXE (Ring 3 Session Supervisor)
 *
 * Manages the Ring 3 first-boot OOBE and desktop shell lifecycle:
 *   - Queries HKLM\SYSTEM\Setup\OobeComplete via SYSCALL64_M68_REG_QUERY
 *   - When --shell <path> [args...] is passed: supervises the specified Ring 3
 *     shell (e.g. \QUAL\PRGNSHL.EXE or \APEX\PARAGONSHELL.EXE) with crash-only
 *     respawn via SYSCALL64_M68_REPORT_SHELL_EXIT (clean exit 0 stops without
 *     respawn; 0xC0000005 respawns up to 2x; 3x falls back to \APEX\CMD.EXE).
 *   - When OobeComplete == 0: launches \APEX\OOBE.EXE via CreateProcessA +
 *     WaitForSingleObject; on clean exit 0 + OobeComplete == 1 supervises Shell=.
 *   - When OobeComplete == 1: skips OOBE and supervises configured Shell=.
 *   - When OobeComplete is absent and no --shell override is given: runs M68
 *     supervision contract verification ([WINLOGON] SUPERVISION_PASS).
 * ============================================================================ */
#include <stdint.h>

#define STD_OUTPUT_HANDLE               ((uint32_t)-11)
#define STATUS_SUCCESS                  0x00000000U
#define STATUS_CONTROL_C_EXIT           0xC000013AU
#define STATUS_ACCESS_VIOLATION         0xC0000005U
#define INFINITE                        0xFFFFFFFFU
#define REG_DWORD                       4U

#define SYSCALL64_M68_GET_SHELL_PATH    0x2070U
#define SYSCALL64_M68_SET_SHELL_PATH    0x2071U
#define SYSCALL64_M68_REPORT_SHELL_EXIT 0x2072U
#define SYSCALL64_M68_MARK_BOOT_OK      0x2073U
#define SYSCALL64_M68_TRIGGER_ROLLBACK  0x2077U
#define SYSCALL64_M68_REG_QUERY         0x2078U

#define M68_ACTION_STOP                 0U
#define M68_ACTION_RESPAWN_SHELL        1U
#define M68_ACTION_FALLBACK_CMD         2U
#define M68_MAX_SHELL_PATH              128U

typedef void    *HANDLE;
typedef uint32_t DWORD;
typedef int      BOOL;

typedef struct _M68_SHELL_EXIT_REQ {
    uint32_t ShellPid;
    uint32_t ExitStatus;
    uint32_t OutAction;
    uint32_t Pad;
    char     OutNextPath[M68_MAX_SHELL_PATH];
} M68_SHELL_EXIT_REQ;

typedef struct _M68_REG_IO_REQ {
    char     KeyPath[128];
    char     ValueName[64];
    uint32_t Type;
    uint32_t DataLength;
    uint8_t  Data[256];
} M68_REG_IO_REQ;

typedef struct _STARTUPINFOA {
    DWORD    cb;
    char    *lpReserved;
    char    *lpDesktop;
    char    *lpTitle;
    DWORD    dwX, dwY, dwXSize, dwYSize;
    DWORD    dwXCountChars, dwYCountChars;
    DWORD    dwFillAttribute;
    DWORD    dwFlags;
    uint16_t wShowWindow;
    uint16_t cbReserved2;
    uint8_t *lpReserved2;
    HANDLE   hStdInput;
    HANDLE   hStdOutput;
    HANDLE   hStdError;
} STARTUPINFOA;

typedef struct _PROCESS_INFORMATION {
    HANDLE hProcess;
    HANDLE hThread;
    DWORD  dwProcessId;
    DWORD  dwThreadId;
} PROCESS_INFORMATION;

__declspec(dllimport) HANDLE __stdcall GetStdHandle(DWORD nStdHandle);
__declspec(dllimport) BOOL   __stdcall WriteFile(HANDLE hFile, const void *lpBuffer,
                                                 DWORD nNumberOfBytesToWrite,
                                                 DWORD *lpNumberOfBytesWritten,
                                                 void *lpOverlapped);
__declspec(dllimport) BOOL   __stdcall CreateProcessA(const char *lpApp, char *lpCmd,
                                                      void *lpPA, void *lpTA,
                                                      BOOL bInherit, DWORD dwFlags,
                                                      void *lpEnv, const char *lpDir,
                                                      STARTUPINFOA *lpSI,
                                                      PROCESS_INFORMATION *lpPI);
__declspec(dllimport) DWORD  __stdcall WaitForSingleObject(HANDLE hHandle, DWORD dwMs);
__declspec(dllimport) BOOL   __stdcall GetExitCodeProcess(HANDLE hProcess, DWORD *lpExitCode);
__declspec(dllimport) BOOL   __stdcall CloseHandle(HANDLE hObj);
__declspec(dllimport) char  *__stdcall GetCommandLineA(void);
__declspec(dllimport) void   __stdcall ExitProcess(DWORD uExitCode);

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

static void wlog_puts(HANDLE hOut, const char *s) {
    DWORD len = 0, written = 0;
    while (s[len]) len++;
    if (len > 0) (void)WriteFile(hOut, s, len, &written, (void *)0);
}

static int wlog_streq(const char *a, const char *b) {
    while (*a && *b) {
        if (*a != *b) return 0;
        a++; b++;
    }
    return (*a == '\0' && *b == '\0');
}

static int wlog_starts_with(const char *s, const char *prefix) {
    while (*prefix) {
        if (*s++ != *prefix++) return 0;
    }
    return 1;
}

static void wlog_zero(void *p, uint32_t n) {
    uint8_t *b = (uint8_t *)p;
    for (uint32_t i = 0; i < n; ++i) b[i] = 0U;
}

static void wlog_strcpy(char *dst, uint32_t cap, const char *src) {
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

static void wlog_append(char *dst, uint32_t cap, const char *src) {
    uint32_t i = 0U;
    while (i < cap && dst[i] != '\0') i++;
    uint32_t j = 0U;
    while (i + 1U < cap && src[j] != '\0') dst[i++] = src[j++];
    if (i < cap) dst[i] = '\0';
}

static int wlog_query_oobe_complete(uint32_t *out_val) {
    M68_REG_IO_REQ req;
    wlog_zero(&req, sizeof(req));
    wlog_strcpy(req.KeyPath, sizeof(req.KeyPath), "SYSTEM\\Setup");
    wlog_strcpy(req.ValueName, sizeof(req.ValueName), "OobeComplete");
    req.DataLength = sizeof(req.Data);
    if (sys64_call(SYSCALL64_M68_REG_QUERY, (uint64_t)(uintptr_t)&req, 0, 0, 0) != STATUS_SUCCESS) {
        return 0;
    }
    if (req.Type == REG_DWORD && req.DataLength == 4U) {
        *out_val = *(const uint32_t *)req.Data;
        return 1;
    }
    return 0;
}

static int wlog_run_child(const char *app_path, char *cmd_buf, DWORD *out_exit, DWORD *out_pid) {
    STARTUPINFOA si;
    PROCESS_INFORMATION pi;
    wlog_zero(&si, sizeof(si));
    wlog_zero(&pi, sizeof(pi));
    si.cb = (DWORD)sizeof(si);
    if (!CreateProcessA(app_path, cmd_buf, (void *)0, (void *)0, 0, 0U,
                        (void *)0, (const char *)0, &si, &pi)) {
        return 0;
    }
    if (out_pid) *out_pid = pi.dwProcessId;
    (void)WaitForSingleObject(pi.hProcess, INFINITE);
    DWORD ec = 0U;
    (void)GetExitCodeProcess(pi.hProcess, &ec);
    if (out_exit) *out_exit = ec;
    if (pi.hThread) (void)CloseHandle(pi.hThread);
    if (pi.hProcess) (void)CloseHandle(pi.hProcess);
    return 1;
}

/* Parse optional "--shell <path> [rest...]" from command line.
 * Returns 1 if found, 0 otherwise. */
static int wlog_parse_shell_override(const char *cmd, char *out_path, uint32_t path_cap,
                                     char *out_args, uint32_t args_cap) {
    if (!cmd) return 0;
    const char *p = cmd;
    while (*p) {
        if (wlog_starts_with(p, "--shell ")) {
            p += 8;
            while (*p == ' ') p++;
            uint32_t i = 0U;
            while (*p && *p != ' ' && i + 1U < path_cap) {
                out_path[i++] = *p++;
            }
            out_path[i] = '\0';
            while (*p == ' ') p++;
            wlog_strcpy(out_args, args_cap, p);
            return out_path[0] != '\0';
        }
        p++;
    }
    return 0;
}

/* Supervise a Ring 3 desktop shell with crash-only respawn via SYSCALL64_M68_REPORT_SHELL_EXIT. */
static void wlog_supervise_shell(HANDLE hOut, const char *shell_path, const char *shell_args) {
    uint32_t attempts = 0U;
    for (;;) {
        char sh_cmd[256];
        wlog_strcpy(sh_cmd, sizeof(sh_cmd), shell_path);
        if (shell_args && shell_args[0] != '\0') {
            wlog_append(sh_cmd, sizeof(sh_cmd), " ");
            wlog_append(sh_cmd, sizeof(sh_cmd), shell_args);
        }

        DWORD sh_ec = 0U, sh_pid = 0U;
        if (!wlog_run_child(shell_path, sh_cmd, &sh_ec, &sh_pid)) {
            if (attempts == 0U && wlog_streq(shell_path, "\\APEX\\PARAGONSHELL.EXE")) {
                wlog_puts(hOut, "[WINLOGON] PARAGONSHELL_ABSENT -> fallback=\\APEX\\PRGNDESK.EXE\r\n");
                shell_path = "\\APEX\\PRGNDESK.EXE";
                continue;
            }
            wlog_puts(hOut, "[WINLOGON] FAIL: could not launch Shell=\r\n");
            ExitProcess(1);
        }

        M68_SHELL_EXIT_REQ req;
        wlog_zero(&req, sizeof(req));
        req.ShellPid = sh_pid ? sh_pid : (4400U + attempts);
        req.ExitStatus = sh_ec;
        (void)sys64_call(SYSCALL64_M68_REPORT_SHELL_EXIT,
                         (uint64_t)(uintptr_t)&req, (attempts == 0U) ? 1ULL : 0ULL, 0, 0);

        if (req.OutAction == M68_ACTION_STOP) {
            wlog_puts(hOut, "[WINLOGON] SHELL_CLEAN_EXIT_STOP\r\n");
            wlog_puts(hOut, "[WINLOGON] SESSION_HANDOFF_OK\r\n");
            ExitProcess(0);
        }
        attempts++;
        if (req.OutAction == M68_ACTION_FALLBACK_CMD || attempts >= 3U) {
            wlog_puts(hOut, "[WINLOGON] SHELL_CRASH_FALLBACK_CMD=\\APEX\\CMD.EXE\r\n");
            ExitProcess(0);
        }
        wlog_puts(hOut, "[WINLOGON] SHELL_CRASH_RESPAWN\r\n");
    }
}

static void wlog_run_m68_contract_selftest(HANDLE hOut) {
    char shell_path[M68_MAX_SHELL_PATH];
    M68_SHELL_EXIT_REQ req;
    int fails = 0;

    wlog_zero(shell_path, sizeof(shell_path));
    if (sys64_call(SYSCALL64_M68_GET_SHELL_PATH, (uint64_t)(uintptr_t)shell_path,
                   sizeof(shell_path), 0, 0) != STATUS_SUCCESS ||
        !wlog_streq(shell_path, "\\APEX\\PARAGONSHELL.EXE")) {
        wlog_puts(hOut, "[WINLOGON] FAIL: default Shell= mismatch\r\n");
        fails++;
    }

    wlog_zero(&req, sizeof(req));
    req.ShellPid = 4100U;
    req.ExitStatus = 0U;
    if (sys64_call(SYSCALL64_M68_REPORT_SHELL_EXIT, (uint64_t)(uintptr_t)&req,
                   0, 0, 0) != STATUS_SUCCESS ||
        req.OutAction != M68_ACTION_STOP) {
        wlog_puts(hOut, "[WINLOGON] FAIL: clean exit 0 should STOP\r\n");
        fails++;
    }

    wlog_zero(&req, sizeof(req));
    req.ShellPid = 4101U;
    req.ExitStatus = STATUS_CONTROL_C_EXIT;
    if (sys64_call(SYSCALL64_M68_REPORT_SHELL_EXIT, (uint64_t)(uintptr_t)&req,
                   0, 0, 0) != STATUS_SUCCESS ||
        req.OutAction != M68_ACTION_STOP) {
        wlog_puts(hOut, "[WINLOGON] FAIL: Ctrl-C exit should STOP\r\n");
        fails++;
    }

    for (uint32_t c = 1U; c <= 3U; ++c) {
        wlog_zero(&req, sizeof(req));
        req.ShellPid = 4200U + c;
        req.ExitStatus = STATUS_ACCESS_VIOLATION;
        uint32_t st = sys64_call(SYSCALL64_M68_REPORT_SHELL_EXIT,
                                 (uint64_t)(uintptr_t)&req, 0, 0, 0);
        uint32_t want = (c < 3U) ? M68_ACTION_RESPAWN_SHELL : M68_ACTION_FALLBACK_CMD;
        if (st != STATUS_SUCCESS || req.OutAction != want) {
            wlog_puts(hOut, "[WINLOGON] FAIL: crash respawn policy mismatch\r\n");
            fails++;
        }
        if (c == 3U && !wlog_streq(req.OutNextPath, "\\APEX\\CMD.EXE")) {
            wlog_puts(hOut, "[WINLOGON] FAIL: 3x crash did not fallback to CMD.EXE\r\n");
            fails++;
        }
    }

    const char *alt_shell = "\\APEX\\WO8QT.EXE";
    if (sys64_call(SYSCALL64_M68_SET_SHELL_PATH, (uint64_t)(uintptr_t)alt_shell,
                   0ULL, 0, 0) != STATUS_SUCCESS) {
        wlog_puts(hOut, "[WINLOGON] FAIL: SetShellPath(WO8QT) failed\r\n");
        fails++;
    }
    wlog_zero(shell_path, sizeof(shell_path));
    if (sys64_call(SYSCALL64_M68_GET_SHELL_PATH, (uint64_t)(uintptr_t)shell_path,
                   sizeof(shell_path), 0, 0) != STATUS_SUCCESS ||
        !wlog_streq(shell_path, alt_shell)) {
        wlog_puts(hOut, "[WINLOGON] FAIL: swapped Shell= readback mismatch\r\n");
        fails++;
    }
    if (sys64_call(SYSCALL64_M68_TRIGGER_ROLLBACK, 0, 0, 0, 0) != STATUS_SUCCESS) {
        wlog_puts(hOut, "[WINLOGON] FAIL: LKG rollback failed\r\n");
        fails++;
    }
    wlog_zero(shell_path, sizeof(shell_path));
    if (sys64_call(SYSCALL64_M68_GET_SHELL_PATH, (uint64_t)(uintptr_t)shell_path,
                   sizeof(shell_path), 0, 0) != STATUS_SUCCESS ||
        !wlog_streq(shell_path, "\\APEX\\PARAGONSHELL.EXE")) {
        wlog_puts(hOut, "[WINLOGON] FAIL: LKG rollback did not restore PARAGONSHELL.EXE\r\n");
        fails++;
    }

    (void)sys64_call(SYSCALL64_M68_MARK_BOOT_OK, 0, 0, 0, 0);

    if (fails == 0) {
        wlog_puts(hOut, "[WINLOGON] SUPERVISION_PASS\r\n");
        ExitProcess(0);
    } else {
        wlog_puts(hOut, "[WINLOGON] SUPERVISION_FAIL\r\n");
        ExitProcess(1);
    }
}

void mainCRTStartup(void) {
    HANDLE hOut = GetStdHandle(STD_OUTPUT_HANDLE);
    const char *my_cmd = GetCommandLineA();
    uint32_t oobe_val = 0U;
    int has_oobe = wlog_query_oobe_complete(&oobe_val);

    wlog_puts(hOut, "[WINLOGON] Starting Ring 3 session supervisor...\r\n");

    /* M71 direct shell supervision override (--shell <path> [args...]) */
    char override_path[M68_MAX_SHELL_PATH];
    char override_args[192];
    wlog_zero(override_path, sizeof(override_path));
    wlog_zero(override_args, sizeof(override_args));
    if (wlog_parse_shell_override(my_cmd, override_path, sizeof(override_path),
                                  override_args, sizeof(override_args))) {
        wlog_puts(hOut, "[WINLOGON] SUPERVISE_SHELL_OVERRIDE=");
        wlog_puts(hOut, override_path);
        wlog_puts(hOut, "\r\n");
        wlog_supervise_shell(hOut, override_path, override_args);
        return;
    }

    /* Pre-built live/diagnostic template without OobeComplete -> run M68 contract self-test */
    if (!has_oobe) {
        wlog_run_m68_contract_selftest(hOut);
        return;
    }

    /* Installed disk with OobeComplete == 0 -> supervise Ring 3 \APEX\OOBE.EXE */
    int force_oobe = 0;
    if (my_cmd) {
        const char *s = my_cmd;
        while (*s) {
            if (s[0] == '-' && s[1] == '-') { force_oobe = 1; break; }
            s++;
        }
    }
    if (oobe_val == 0U || force_oobe) {
        wlog_puts(hOut, "[WINLOGON] OobeComplete=0 -> launching \\APEX\\OOBE.EXE\r\n");
        char oobe_cmd[256];
        wlog_strcpy(oobe_cmd, sizeof(oobe_cmd), "\\APEX\\OOBE.EXE");
        if (my_cmd) {
            const char *p = my_cmd;
            while (*p && *p != ' ') p++;
            while (*p == ' ') p++;
            if (*p != '\0') {
                wlog_append(oobe_cmd, sizeof(oobe_cmd), " ");
                wlog_append(oobe_cmd, sizeof(oobe_cmd), p);
            }
        }

        uint32_t crashes = 0U;
        for (;;) {
            DWORD ec = 0U, pid = 0U;
            if (!wlog_run_child("\\APEX\\OOBE.EXE", oobe_cmd, &ec, &pid)) {
                wlog_puts(hOut, "[WINLOGON] OOBE.EXE not found; proceeding to Shell=\r\n");
                break;
            }
            if (ec == 0U) {
                uint32_t post_val = 0U;
                if (wlog_query_oobe_complete(&post_val) && post_val == 1U) {
                    wlog_puts(hOut, "[WINLOGON] OOBE_COMPLETE -> launching Shell=\r\n");
                    break;
                }
            }
            crashes++;
            M68_SHELL_EXIT_REQ req;
            wlog_zero(&req, sizeof(req));
            req.ShellPid = pid ? pid : (4300U + crashes);
            req.ExitStatus = ec ? ec : STATUS_ACCESS_VIOLATION;
            (void)sys64_call(SYSCALL64_M68_REPORT_SHELL_EXIT,
                             (uint64_t)(uintptr_t)&req, (crashes == 1U) ? 1ULL : 0ULL, 0, 0);
            if (req.OutAction == M68_ACTION_FALLBACK_CMD || crashes >= 3U) {
                wlog_puts(hOut, "[WINLOGON] OOBE_CRASH_RECOVERY fallback=\\APEX\\CMD.EXE\r\n");
                ExitProcess(0);
            }
            wlog_puts(hOut, "[WINLOGON] OOBE_CRASH_RESPAWN\r\n");
        }
    } else {
        wlog_puts(hOut, "[WINLOGON] OOBE_SKIPPED OobeComplete=1\r\n");
    }

    /* Launch & supervise configured Shell= (default \APEX\PRGNDESK.EXE, M73 switches to PARAGONSHELL.EXE) */
    char shell_path[M68_MAX_SHELL_PATH];
    wlog_zero(shell_path, sizeof(shell_path));
    if (sys64_call(SYSCALL64_M68_GET_SHELL_PATH, (uint64_t)(uintptr_t)shell_path,
                   sizeof(shell_path), 0, 0) != STATUS_SUCCESS || shell_path[0] == '\0') {
        wlog_strcpy(shell_path, sizeof(shell_path), "\\APEX\\PARAGONSHELL.EXE");
    }

    wlog_supervise_shell(hOut, shell_path, (const char *)0);
}
