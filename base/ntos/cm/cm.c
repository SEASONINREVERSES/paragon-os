#include "apex_types.h"
#include "apex_hal.h"
#include "apex_ke.h"
#include "apex_cm.h"
#include "apex_cmlib.h"
#include "apex_io.h"

#define CM_POOL_TAG 0x206D4341U /* 'ACm ' */

static uint8_t *g_HiveBuffer = NULL;
static SIZE_T   g_HiveSize   = 0;
static BOOLEAN  g_HiveLoaded = FALSE;

void CmInitializeRegistry(void) {
    g_HiveBuffer = NULL;
    g_HiveSize   = 0;
    g_HiveLoaded = FALSE;
}

NTSTATUS CmLoadHiveFromBuffer(const uint8_t *hive_data, SIZE_T hive_size) {
    NTSTATUS status = CmlibValidateHive(hive_data, hive_size);
    if (!NT_SUCCESS(status)) {
        return status;
    }

    const CM_HIVE_HEADER *hdr = (const CM_HIVE_HEADER *)hive_data;

    if (g_HiveBuffer) {
        ExFreePoolWithTag(g_HiveBuffer, CM_POOL_TAG);
        g_HiveBuffer = NULL;
    }

    g_HiveBuffer = (uint8_t *)ExAllocatePoolWithTag(hdr->TotalSize, CM_POOL_TAG);
    if (!g_HiveBuffer) {
        return STATUS_NO_MEMORY;
    }
    for (SIZE_T i = 0; i < hdr->TotalSize; ++i) {
        g_HiveBuffer[i] = hive_data[i];
    }
    g_HiveSize   = hdr->TotalSize;
    g_HiveLoaded = TRUE;
    return STATUS_SUCCESS;
}

NTSTATUS CmQueryValue(PCSTR key_path,
                      PCSTR value_name,
                      ULONG *out_type,
                      PVOID out_buffer,
                      ULONG *in_out_length) {
    if (!g_HiveLoaded) {
        return STATUS_INVALID_PARAMETER;
    }
    return CmlibQueryValue(g_HiveBuffer,
                           g_HiveSize,
                           key_path,
                           value_name,
                           out_type,
                           out_buffer,
                           in_out_length);
}

NTSTATUS CmSetValue(PCSTR key_path,
                    PCSTR value_name,
                    ULONG type,
                    const void *data,
                    ULONG length) {
    if (!key_path || !value_name) return STATUS_INVALID_PARAMETER;
    if (length > 0U && !data) return STATUS_INVALID_PARAMETER;

    CMLIB_BUILDER *bld = (CMLIB_BUILDER *)ExAllocatePoolWithTag(
        sizeof(CMLIB_BUILDER), CM_POOL_TAG);
    if (!bld) return STATUS_NO_MEMORY;

    NTSTATUS st = STATUS_SUCCESS;
    if (g_HiveLoaded && g_HiveBuffer && g_HiveSize >= sizeof(CM_HIVE_HEADER)) {
        st = CmlibBuilderLoadFromHive(bld, g_HiveBuffer, g_HiveSize);
    } else {
        CmlibBuilderInit(bld);
    }
    if (NT_SUCCESS(st)) {
        st = CmlibBuilderSetValue(bld, key_path, value_name, type, data, length);
    }

    uint8_t *tmp_out = NULL;
    SIZE_T out_sz = 0U;
    if (NT_SUCCESS(st)) {
        const SIZE_T out_cap = 65536U;
        tmp_out = (uint8_t *)ExAllocatePoolWithTag(out_cap, CM_POOL_TAG);
        if (!tmp_out) {
            st = STATUS_NO_MEMORY;
        } else {
            st = CmlibBuilderFinalize(bld, tmp_out, out_cap, &out_sz);
        }
    }

    ExFreePoolWithTag(bld, CM_POOL_TAG);

    if (NT_SUCCESS(st) && tmp_out && out_sz >= sizeof(CM_HIVE_HEADER)) {
        st = CmLoadHiveFromBuffer(tmp_out, out_sz);
    }
    if (tmp_out) {
        ExFreePoolWithTag(tmp_out, CM_POOL_TAG);
    }
    return st;
}

NTSTATUS CmFlushHiveToDisk(void) {
    if (!g_HiveLoaded || !g_HiveBuffer || g_HiveSize < sizeof(CM_HIVE_HEADER)) {
        return STATUS_INVALID_PARAMETER;
    }
    NTSTATUS st = CmlibValidateHive(g_HiveBuffer, g_HiveSize);
    if (!NT_SUCCESS(st)) return st;
#ifdef APEX_HOST_BUILD
    return STATUS_SUCCESS;
#else
    /* Dual-copy atomic hive persistence: backup first, then primary SYSTEM.HIV */
    st = Fat32WriteWholeFile("\\APEX\\SYSTEM.BAK", g_HiveBuffer, (uint32_t)g_HiveSize, 2U);
    if (!NT_SUCCESS(st)) return st;
    st = Fat32WriteWholeFile("\\APEX\\SYSTEM.HIV", g_HiveBuffer, (uint32_t)g_HiveSize, 2U);
    return st;
#endif
}

void CmDumpRegistry(void) {
    if (!g_HiveLoaded) {
        HalDisplayString("  (No Registry Hive mounted)\n");
        return;
    }
    const CM_HIVE_HEADER *hdr = (const CM_HIVE_HEADER *)g_HiveBuffer;
    const CM_HIVE_KEY_DISK *keys =
        (const CM_HIVE_KEY_DISK *)(g_HiveBuffer + sizeof(CM_HIVE_HEADER));
    const CM_HIVE_VALUE_DISK *vals =
        (const CM_HIVE_VALUE_DISK *)(keys + hdr->KeyCount);

    HalDisplayString("Mounted Registry Hive (Keys=");
    HalPrintDec(hdr->KeyCount);
    HalDisplayString(", Values=");
    HalPrintDec(hdr->ValueCount);
    HalDisplayString("):\n");

    for (uint32_t k = 0; k < hdr->KeyCount; ++k) {
        HalDisplayString("  [");
        const char *kname = (const char *)(g_HiveBuffer + keys[k].NameOffset);
        for (uint32_t c = 0; c < keys[k].NameLength; ++c) HalPutChar(kname[c]);
        HalDisplayString("]\n");

        uint32_t start = keys[k].FirstValueIndex;
        uint32_t end   = start + keys[k].ValueCount;
        for (uint32_t v = start; v < end && v < hdr->ValueCount; ++v) {
            HalDisplayString("    ");
            const char *vname = (const char *)(g_HiveBuffer + vals[v].NameOffset);
            for (uint32_t c = 0; c < vals[v].NameLength; ++c) HalPutChar(vname[c]);
            HalDisplayString(" = ");
            if (vals[v].Type == REG_DWORD && vals[v].DataLength == 4U) {
                ULONG dw = *(const uint32_t *)(g_HiveBuffer + vals[v].DataOffset);
                HalPrintHex(dw);
            } else if (vals[v].Type == REG_SZ) {
                HalPutChar('"');
                const char *s = (const char *)(g_HiveBuffer + vals[v].DataOffset);
                for (uint32_t c = 0; c < vals[v].DataLength && s[c] != '\0'; ++c) {
                    HalPutChar(s[c]);
                }
                HalPutChar('"');
            } else {
                HalDisplayString("<REG_BINARY ");
                HalPrintDec(vals[v].DataLength);
                HalDisplayString(" bytes>");
            }
            HalDisplayString("\n");
        }
    }
}
