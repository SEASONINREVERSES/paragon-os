#ifndef APEX_ISO9660_H
#define APEX_ISO9660_H

#include "apex_types.h"
#include "apex_io.h"

#define ISO9660_SECTOR_SIZE 2048U
#define ISO9660_INVALID_DISK_ID 0xFFFFFFFFU

typedef NTSTATUS (*ISO9660_READ_BLOCK_FN)(void *ctx, uint32_t lba, void *buf2048);

typedef struct _ISO9660_VOLUME_INFO {
    BOOLEAN  Mounted;
    uint32_t VolumeBlocks;
    uint32_t LogicalBlockSize;
    uint32_t RootExtentLba;
    uint32_t RootDataLen;
    uint32_t SourceDiskId;
    uint32_t SourceBusType;
    char     SourceDevName[16];
    char     VolumeId[33];
} ISO9660_VOLUME_INFO;

NTSTATUS Iso9660Mount(ISO9660_READ_BLOCK_FN read_fn, void *ctx);
NTSTATUS Iso9660MountAtapi(void);
NTSTATUS Iso9660MountBootMedia(void);
void     Iso9660Unmount(void);
BOOLEAN  Iso9660IsMounted(void);
const ISO9660_VOLUME_INFO *Iso9660GetVolumeInfo(void);

NTSTATUS Iso9660GetAttributes(PCSTR path, ULONG *out_attr, ULONG *out_size);
NTSTATUS Iso9660StatFile(PCSTR path, uint32_t *out_extent_lba, uint32_t *out_size, BOOLEAN *out_is_dir);
NTSTATUS Iso9660EnumDirectory(PCSTR dir_path, PCSTR pattern,
                              FAT32_ENUM_ENTRY *out_entries, ULONG max_entries,
                              ULONG *out_count);
NTSTATUS Iso9660ReadWholeFile(PCSTR path, uint8_t **out_buf, SIZE_T *out_size);
NTSTATUS Iso9660ReadFileRange(PCSTR path, uint32_t offset, void *buf, uint32_t len, uint32_t *out_read);

#endif /* APEX_ISO9660_H */
