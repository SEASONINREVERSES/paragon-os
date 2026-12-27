/* ============================================================================
 * Paragon OS — ADVAPI32.DLL (Ring 3 CryptoAPI, RtlGenRandom & CM Registry)
 *
 * Exports:
 *   SystemFunction036 (RtlGenRandom backed by kernel CSPRNG 0x2024)
 *   CryptAcquireContextA / CryptAcquireContextW / CryptGenRandom / CryptReleaseContext
 *   GetUserNameA / GetUserNameW (backed by HKLM\SOFTWARE\Paragon\Profile\UserName)
 *   RegOpenKeyExA / RegOpenKeyExW / RegCreateKeyExA / RegCreateKeyExW
 *   RegQueryValueExA / RegQueryValueExW / RegSetValueExA / RegSetValueExW
 *   RegFlushKey / RegCloseKey / RegNotifyChangeKeyValue
 * ============================================================================ */
#include <stdint.h>

#define SYSCALL64_CSPRNG_GEN      0x2024ULL
#define SYSCALL64_M68_REG_QUERY   0x2078ULL
#define SYSCALL64_M68_REG_SET     0x2079ULL
#define SYSCALL64_M68_REG_FLUSH   0x207AULL

#define STATUS_SUCCESS            ((int32_t)0x00000000)
#define ERROR_SUCCESS             0L
#define ERROR_FILE_NOT_FOUND      2L
#define ERROR_INVALID_HANDLE      6L
#define ERROR_INVALID_PARAMETER   87L
#define ERROR_MORE_DATA           234L
#define REG_SZ                    1U
#define REG_DWORD                 4U
#define PROV_HANDLE_MAGIC         ((uint64_t)0xA9E5C001ULL)
#define REG_HANDLE_BASE           ((uint64_t)0x52454710ULL)
#define REG_MAX_SLOTS             16U
#define M68_REG_KEY_MAX           128U
#define M68_REG_VAL_MAX           64U
#define M68_REG_DATA_MAX          256U

typedef int32_t   LONG;
typedef int32_t   NTSTATUS;
typedef uint32_t  DWORD;
typedef uint32_t  ULONG;
typedef int       BOOL;
typedef uint16_t  WCHAR;
typedef const char  *LPCSTR;
typedef const WCHAR *LPCWSTR;
typedef void     *HKEY;
typedef void     *HINSTANCE;

typedef struct _M68_REG_IO_REQ {
    char     KeyPath[M68_REG_KEY_MAX];
    char     ValueName[M68_REG_VAL_MAX];
    uint32_t Type;
    uint32_t DataLength;
    uint8_t  Data[M68_REG_DATA_MAX];
} M68_REG_IO_REQ;

typedef struct _ADV_REG_SLOT {
    uint8_t InUse;
    char    KeyPath[M68_REG_KEY_MAX];
} ADV_REG_SLOT;

static ADV_REG_SLOT g_RegSlots[REG_MAX_SLOTS];

static inline uint64_t apex_syscall2(uint64_t num, uint64_t a0, uint64_t a1) {
    uint64_t ret;
    register uint64_t r10 __asm__("r10") = a0;
    register uint64_t rdx __asm__("rdx") = a1;
    __asm__ __volatile__ (
        "syscall"
        : "=a"(ret)
        : "a"(num), "r"(r10), "r"(rdx)
        : "rcx", "r11", "memory"
    );
    return ret;
}

static int32_t adv32_syscall4(uint64_t ord, uint64_t a0, uint64_t a1, uint64_t a2, uint64_t a3) {
    register uint64_t r10 __asm__("r10") = a0;
    register uint64_t rdx __asm__("rdx") = a1;
    register uint64_t r8  __asm__("r8")  = a2;
    register uint64_t r9  __asm__("r9")  = a3;
    uint64_t ret;
    __asm__ __volatile__ ("syscall"
        : "=a"(ret), "+r"(r10), "+r"(rdx), "+r"(r8), "+r"(r9)
        : "a"(ord) : "rcx", "r11", "memory");
    return (int32_t)ret;
}

static void adv_zero(void *p, uint32_t n) {
    uint8_t *b = (uint8_t *)p;
    for (uint32_t i = 0U; i < n; ++i) b[i] = 0U;
}

static uint32_t adv_strlen(const char *s) {
    uint32_t n = 0U;
    if (!s) return 0U;
    while (s[n] != '\0') n++;
    return n;
}

static void adv_strcpy_lim(char *dst, uint32_t cap, const char *src) {
    if (!dst || cap == 0U) return;
    uint32_t i = 0U;
    if (src) {
        while (i + 1U < cap && src[i] != '\0') {
            dst[i] = src[i];
            i++;
        }
    }
    dst[i] = '\0';
}

static void adv_wstrcpy_to_ascii(char *dst, uint32_t cap, LPCWSTR src) {
    if (!dst || cap == 0U) return;
    uint32_t i = 0U;
    if (src) {
        while (i + 1U < cap && src[i] != 0U) {
            dst[i] = (char)(src[i] & 0x7FU);
            i++;
        }
    }
    dst[i] = '\0';
}

static const char *adv_strip_hklm(const char *p) {
    if (!p) return "";
    /* Strip optional leading HKLM\ or HKEY_LOCAL_MACHINE\ */
    const char *p1 = "HKLM\\";
    uint32_t i = 0U;
    while (p1[i] && (p[i] == p1[i] || p[i] == (char)(p1[i] + 32))) i++;
    if (p1[i] == '\0') return p + i;
    while (*p == '\\') p++;
    return p;
}

static LONG adv_alloc_key_slot(const char *subkey, HKEY *phkResult) {
    if (!phkResult) return ERROR_INVALID_PARAMETER;
    const char *norm = adv_strip_hklm(subkey ? subkey : "");
    for (uint32_t i = 0U; i < REG_MAX_SLOTS; ++i) {
        if (!g_RegSlots[i].InUse) {
            g_RegSlots[i].InUse = 1U;
            adv_strcpy_lim(g_RegSlots[i].KeyPath, M68_REG_KEY_MAX, norm);
            *phkResult = (HKEY)(uintptr_t)(REG_HANDLE_BASE + i);
            return ERROR_SUCCESS;
        }
    }
    /* Fallback: reuse slot 0 if caller leaked handles */
    g_RegSlots[0].InUse = 1U;
    adv_strcpy_lim(g_RegSlots[0].KeyPath, M68_REG_KEY_MAX, norm);
    *phkResult = (HKEY)(uintptr_t)REG_HANDLE_BASE;
    return ERROR_SUCCESS;
}

static const char *adv_lookup_key_slot(HKEY hKey) {
    uint64_t hv = (uint64_t)(uintptr_t)hKey;
    if (hv >= REG_HANDLE_BASE && hv < REG_HANDLE_BASE + REG_MAX_SLOTS) {
        uint32_t idx = (uint32_t)(hv - REG_HANDLE_BASE);
        if (g_RegSlots[idx].InUse) return g_RegSlots[idx].KeyPath;
    }
    return (const char *)0;
}

__declspec(dllexport) BOOL __stdcall SystemFunction036(void *RandomBuffer, ULONG RandomBufferLength) {
    if (!RandomBuffer || RandomBufferLength == 0U) return 0;
    uint8_t *p = (uint8_t *)RandomBuffer;
    ULONG off = 0U;
    while (off < RandomBufferLength) {
        ULONG chunk = RandomBufferLength - off;
        if (chunk > 4096U) chunk = 4096U;
        if ((NTSTATUS)apex_syscall2(SYSCALL64_CSPRNG_GEN, (uint64_t)(uintptr_t)(p + off), (uint64_t)chunk) != STATUS_SUCCESS) {
            return 0;
        }
        off += chunk;
    }
    return 1;
}

__declspec(dllexport) BOOL __stdcall CryptAcquireContextA(
    uint64_t *phProv, LPCSTR szContainer, LPCSTR szProvider, DWORD dwProvType, DWORD dwFlags) {
    (void)szContainer; (void)szProvider; (void)dwProvType; (void)dwFlags;
    if (!phProv) return 0;
    *phProv = PROV_HANDLE_MAGIC;
    return 1;
}

__declspec(dllexport) BOOL __stdcall CryptAcquireContextW(
    uint64_t *phProv, LPCWSTR szContainer, LPCWSTR szProvider, DWORD dwProvType, DWORD dwFlags) {
    (void)szContainer; (void)szProvider; (void)dwProvType; (void)dwFlags;
    if (!phProv) return 0;
    *phProv = PROV_HANDLE_MAGIC;
    return 1;
}

__declspec(dllexport) BOOL __stdcall CryptGenRandom(uint64_t hProv, DWORD dwLen, uint8_t *pbBuffer) {
    (void)hProv;
    return SystemFunction036(pbBuffer, dwLen);
}

__declspec(dllexport) BOOL __stdcall CryptReleaseContext(uint64_t hProv, DWORD dwFlags) {
    (void)dwFlags;
    return (hProv == PROV_HANDLE_MAGIC) ? 1 : 0;
}

static void adv_resolve_username(char *out, uint32_t cap) {
    M68_REG_IO_REQ req;
    adv_zero(&req, sizeof(req));
    adv_strcpy_lim(req.KeyPath, M68_REG_KEY_MAX, "SOFTWARE\\Paragon\\Profile");
    adv_strcpy_lim(req.ValueName, M68_REG_VAL_MAX, "UserName");
    req.DataLength = M68_REG_DATA_MAX;
    if (adv32_syscall4(SYSCALL64_M68_REG_QUERY, (uint64_t)(uintptr_t)&req, 0ULL, 0ULL, 0ULL) == STATUS_SUCCESS &&
        req.Type == REG_SZ && req.DataLength > 0U && req.Data[0] != 0U) {
        uint32_t i = 0U;
        while (i + 1U < cap && i < req.DataLength && req.Data[i] != 0U) {
            out[i] = (char)req.Data[i];
            i++;
        }
        out[i] = '\0';
        if (i > 0U) return;
    }
    adv_strcpy_lim(out, cap, "Admin");
}

__declspec(dllexport) BOOL __stdcall GetUserNameA(char *lpBuffer, DWORD *pcbBuffer) {
    char user[64];
    if (!pcbBuffer) return 0;
    adv_resolve_username(user, sizeof(user));
    DWORD needed = adv_strlen(user) + 1U;
    if (!lpBuffer || *pcbBuffer < needed) {
        *pcbBuffer = needed;
        return 0;
    }
    for (DWORD i = 0U; i < needed; ++i) lpBuffer[i] = user[i];
    *pcbBuffer = needed;
    return 1;
}

__declspec(dllexport) BOOL __stdcall GetUserNameW(WCHAR *lpBuffer, DWORD *pcbBuffer) {
    char user[64];
    if (!pcbBuffer) return 0;
    adv_resolve_username(user, sizeof(user));
    DWORD needed = adv_strlen(user) + 1U;
    if (!lpBuffer || *pcbBuffer < needed) {
        *pcbBuffer = needed;
        return 0;
    }
    for (DWORD i = 0U; i < needed; ++i) lpBuffer[i] = (WCHAR)(uint8_t)user[i];
    *pcbBuffer = needed;
    return 1;
}

__declspec(dllexport) LONG __stdcall RegOpenKeyExA(
    HKEY hKey, LPCSTR lpSubKey, DWORD ulOptions, DWORD samDesired, HKEY *phkResult) {
    (void)hKey; (void)ulOptions; (void)samDesired;
    return adv_alloc_key_slot(lpSubKey, phkResult);
}

__declspec(dllexport) LONG __stdcall RegOpenKeyExW(
    HKEY hKey, LPCWSTR lpSubKey, DWORD ulOptions, DWORD samDesired, HKEY *phkResult) {
    (void)hKey; (void)ulOptions; (void)samDesired;
    char sub[M68_REG_KEY_MAX];
    adv_wstrcpy_to_ascii(sub, sizeof(sub), lpSubKey);
    return adv_alloc_key_slot(sub, phkResult);
}

__declspec(dllexport) LONG __stdcall RegCreateKeyExA(
    HKEY hKey, LPCSTR lpSubKey, DWORD Reserved, LPCSTR lpClass, DWORD dwOptions,
    DWORD samDesired, void *lpSecurityAttributes, HKEY *phkResult, DWORD *lpdwDisposition) {
    (void)hKey; (void)Reserved; (void)lpClass; (void)dwOptions;
    (void)samDesired; (void)lpSecurityAttributes;
    if (lpdwDisposition) *lpdwDisposition = 1U; /* REG_CREATED_NEW_KEY */
    return adv_alloc_key_slot(lpSubKey, phkResult);
}

__declspec(dllexport) LONG __stdcall RegCreateKeyExW(
    HKEY hKey, LPCWSTR lpSubKey, DWORD Reserved, LPCWSTR lpClass, DWORD dwOptions,
    DWORD samDesired, void *lpSecurityAttributes, HKEY *phkResult, DWORD *lpdwDisposition) {
    (void)hKey; (void)Reserved; (void)lpClass; (void)dwOptions;
    (void)samDesired; (void)lpSecurityAttributes;
    if (lpdwDisposition) *lpdwDisposition = 1U;
    char sub[M68_REG_KEY_MAX];
    adv_wstrcpy_to_ascii(sub, sizeof(sub), lpSubKey);
    return adv_alloc_key_slot(sub, phkResult);
}

__declspec(dllexport) LONG __stdcall RegQueryValueExA(
    HKEY hKey, LPCSTR lpValueName, DWORD *lpReserved, DWORD *lpType, uint8_t *lpData, DWORD *lpcbData) {
    (void)lpReserved;
    const char *kpath = adv_lookup_key_slot(hKey);
    if (!kpath || !lpValueName) return ERROR_INVALID_HANDLE;

    M68_REG_IO_REQ req;
    adv_zero(&req, sizeof(req));
    adv_strcpy_lim(req.KeyPath, M68_REG_KEY_MAX, kpath);
    adv_strcpy_lim(req.ValueName, M68_REG_VAL_MAX, lpValueName);
    req.DataLength = M68_REG_DATA_MAX;

    if (adv32_syscall4(SYSCALL64_M68_REG_QUERY, (uint64_t)(uintptr_t)&req, 0ULL, 0ULL, 0ULL) != STATUS_SUCCESS) {
        return ERROR_FILE_NOT_FOUND;
    }
    if (lpType) *lpType = req.Type;
    if (lpcbData) {
        if (lpData && *lpcbData < req.DataLength) {
            *lpcbData = req.DataLength;
            return ERROR_MORE_DATA;
        }
        if (lpData) {
            for (uint32_t i = 0U; i < req.DataLength; ++i) lpData[i] = req.Data[i];
        }
        *lpcbData = req.DataLength;
    }
    return ERROR_SUCCESS;
}

__declspec(dllexport) LONG __stdcall RegQueryValueExW(
    HKEY hKey, LPCWSTR lpValueName, DWORD *lpReserved, DWORD *lpType, uint8_t *lpData, DWORD *lpcbData) {
    char vname[M68_REG_VAL_MAX];
    adv_wstrcpy_to_ascii(vname, sizeof(vname), lpValueName);
    uint8_t tmp[M68_REG_DATA_MAX];
    DWORD tlen = sizeof(tmp);
    DWORD rtype = 0U;
    LONG rc = RegQueryValueExA(hKey, vname, lpReserved, &rtype, tmp, &tlen);
    if (rc != ERROR_SUCCESS) return rc;
    if (lpType) *lpType = rtype;
    if (rtype == REG_SZ) {
        DWORD wbytes = tlen * 2U;
        if (lpcbData) {
            if (lpData && *lpcbData < wbytes) {
                *lpcbData = wbytes;
                return ERROR_MORE_DATA;
            }
            if (lpData) {
                WCHAR *wout = (WCHAR *)lpData;
                for (DWORD i = 0U; i < tlen; ++i) wout[i] = (WCHAR)tmp[i];
            }
            *lpcbData = wbytes;
        }
    } else if (lpcbData) {
        if (lpData && *lpcbData < tlen) {
            *lpcbData = tlen;
            return ERROR_MORE_DATA;
        }
        if (lpData) {
            for (DWORD i = 0U; i < tlen; ++i) lpData[i] = tmp[i];
        }
        *lpcbData = tlen;
    }
    return ERROR_SUCCESS;
}

__declspec(dllexport) LONG __stdcall RegSetValueExA(
    HKEY hKey, LPCSTR lpValueName, DWORD Reserved, DWORD dwType, const uint8_t *lpData, DWORD cbData) {
    (void)Reserved;
    const char *kpath = adv_lookup_key_slot(hKey);
    if (!kpath || !lpValueName || cbData > M68_REG_DATA_MAX) return ERROR_INVALID_PARAMETER;

    M68_REG_IO_REQ req;
    adv_zero(&req, sizeof(req));
    adv_strcpy_lim(req.KeyPath, M68_REG_KEY_MAX, kpath);
    adv_strcpy_lim(req.ValueName, M68_REG_VAL_MAX, lpValueName);
    req.Type = dwType;
    req.DataLength = cbData;
    if (lpData && cbData > 0U) {
        for (DWORD i = 0U; i < cbData; ++i) req.Data[i] = lpData[i];
    }
    int32_t st = adv32_syscall4(SYSCALL64_M68_REG_SET, (uint64_t)(uintptr_t)&req, 0ULL, 0ULL, 0ULL);
    return (st == STATUS_SUCCESS) ? ERROR_SUCCESS : ERROR_INVALID_PARAMETER;
}

__declspec(dllexport) LONG __stdcall RegSetValueExW(
    HKEY hKey, LPCWSTR lpValueName, DWORD Reserved, DWORD dwType, const uint8_t *lpData, DWORD cbData) {
    char vname[M68_REG_VAL_MAX];
    adv_wstrcpy_to_ascii(vname, sizeof(vname), lpValueName);
    if (dwType == REG_SZ && lpData && cbData >= 2U) {
        char abuf[M68_REG_DATA_MAX];
        DWORD wchars = cbData / 2U;
        if (wchars > M68_REG_DATA_MAX) wchars = M68_REG_DATA_MAX;
        const WCHAR *wsrc = (const WCHAR *)lpData;
        for (DWORD i = 0U; i < wchars; ++i) abuf[i] = (char)(wsrc[i] & 0x7FU);
        return RegSetValueExA(hKey, vname, Reserved, dwType, (const uint8_t *)abuf, wchars);
    }
    return RegSetValueExA(hKey, vname, Reserved, dwType, lpData, cbData);
}

__declspec(dllexport) LONG __stdcall RegFlushKey(HKEY hKey) {
    (void)hKey;
    int32_t st = adv32_syscall4(SYSCALL64_M68_REG_FLUSH, 0ULL, 0ULL, 0ULL, 0ULL);
    return (st == STATUS_SUCCESS) ? ERROR_SUCCESS : ERROR_INVALID_PARAMETER;
}

__declspec(dllexport) LONG __stdcall RegCloseKey(HKEY hKey) {
    uint64_t hv = (uint64_t)(uintptr_t)hKey;
    if (hv >= REG_HANDLE_BASE && hv < REG_HANDLE_BASE + REG_MAX_SLOTS) {
        g_RegSlots[hv - REG_HANDLE_BASE].InUse = 0U;
    }
    return ERROR_SUCCESS;
}

__declspec(dllexport) LONG __stdcall RegNotifyChangeKeyValue(
    HKEY hKey, BOOL bWatchSubtree, DWORD dwNotifyFilter, void *hEvent, BOOL fAsynchronous) {
    (void)hKey; (void)bWatchSubtree; (void)dwNotifyFilter; (void)hEvent; (void)fAsynchronous;
    uint64_t tid = 0ULL;
    __asm__ __volatile__ ("movq %%gs:0x48, %0" : "=r"(tid));
    const char *kpath = "HKLM\\SOFTWARE\\PARAGON";
    int32_t st = adv32_syscall4(0x206EULL, 0ULL, (uint64_t)(uintptr_t)kpath, tid ? tid : 1ULL, 0ULL);
    return (st >= 0) ? ERROR_SUCCESS : 87;
}

BOOL __stdcall DllMain(HINSTANCE hinst, DWORD reason, void *reserved) {
    (void)hinst; (void)reason; (void)reserved;
    return 1;
}
