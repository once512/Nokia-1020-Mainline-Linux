#ifndef LUMIA_EFI_H
#define LUMIA_EFI_H

#include <stdint.h>
#include <stddef.h>

typedef uint8_t   UINT8;
typedef uint16_t  UINT16;
typedef uint32_t  UINT32;
typedef uint64_t  UINT64;
typedef int32_t   INT32;
typedef uint32_t  UINTN;
typedef uint8_t   BOOLEAN;
typedef uint16_t  CHAR16;
typedef void      VOID;
typedef VOID     *EFI_HANDLE;
typedef VOID     *EFI_EVENT;
typedef UINTN     EFI_STATUS;
typedef UINT64    EFI_PHYSICAL_ADDRESS;
typedef UINT64    EFI_VIRTUAL_ADDRESS;
typedef UINTN     EFI_TPL;

#define TRUE  1
#define FALSE 0

#define EFI_ERROR_BIT          0x80000000U
#define EFI_SUCCESS            0U
#define EFI_LOAD_ERROR         (EFI_ERROR_BIT | 1U)
#define EFI_INVALID_PARAMETER  (EFI_ERROR_BIT | 2U)
#define EFI_UNSUPPORTED        (EFI_ERROR_BIT | 3U)
#define EFI_BUFFER_TOO_SMALL   (EFI_ERROR_BIT | 5U)
#define EFI_NOT_READY          (EFI_ERROR_BIT | 6U)
#define EFI_OUT_OF_RESOURCES   (EFI_ERROR_BIT | 9U)
#define EFI_NOT_FOUND          (EFI_ERROR_BIT | 14U)
#define EFI_ERROR(s)           (((EFI_STATUS)(s)) & EFI_ERROR_BIT)

#define EFIAPI

typedef struct {
	UINT32 Data1;
	UINT16 Data2;
	UINT16 Data3;
	UINT8  Data4[8];
} EFI_GUID;

typedef struct {
	UINT64 Signature;
	UINT32 Revision;
	UINT32 HeaderSize;
	UINT32 CRC32;
	UINT32 Reserved;
} EFI_TABLE_HEADER;

typedef struct {
	UINT16 Year;
	UINT8  Month;
	UINT8  Day;
	UINT8  Hour;
	UINT8  Minute;
	UINT8  Second;
	UINT8  Pad1;
	UINT32 Nanosecond;
	int16_t TimeZone;
	UINT8  Daylight;
	UINT8  Pad2;
} EFI_TIME;

/* Simple Text Input */
typedef struct {
	UINT16 ScanCode;
	CHAR16 UnicodeChar;
} EFI_INPUT_KEY;

#define SCAN_UP    0x0001
#define SCAN_DOWN  0x0002
#define SCAN_ESC   0x0017

typedef struct _EFI_SIMPLE_TEXT_INPUT_PROTOCOL EFI_SIMPLE_TEXT_INPUT_PROTOCOL;
struct _EFI_SIMPLE_TEXT_INPUT_PROTOCOL {
	EFI_STATUS (EFIAPI *Reset)(EFI_SIMPLE_TEXT_INPUT_PROTOCOL *This, BOOLEAN ExtendedVerification);
	EFI_STATUS (EFIAPI *ReadKeyStroke)(EFI_SIMPLE_TEXT_INPUT_PROTOCOL *This, EFI_INPUT_KEY *Key);
	EFI_EVENT WaitForKey;
};

/* Simple Text Output */
typedef struct _EFI_SIMPLE_TEXT_OUTPUT_PROTOCOL EFI_SIMPLE_TEXT_OUTPUT_PROTOCOL;
struct _EFI_SIMPLE_TEXT_OUTPUT_PROTOCOL {
	EFI_STATUS (EFIAPI *Reset)(EFI_SIMPLE_TEXT_OUTPUT_PROTOCOL *This, BOOLEAN ExtendedVerification);
	EFI_STATUS (EFIAPI *OutputString)(EFI_SIMPLE_TEXT_OUTPUT_PROTOCOL *This, CHAR16 *String);
	EFI_STATUS (EFIAPI *TestString)(EFI_SIMPLE_TEXT_OUTPUT_PROTOCOL *This, CHAR16 *String);
	EFI_STATUS (EFIAPI *QueryMode)(EFI_SIMPLE_TEXT_OUTPUT_PROTOCOL *This, UINTN ModeNumber, UINTN *Columns, UINTN *Rows);
	EFI_STATUS (EFIAPI *SetMode)(EFI_SIMPLE_TEXT_OUTPUT_PROTOCOL *This, UINTN ModeNumber);
	EFI_STATUS (EFIAPI *SetAttribute)(EFI_SIMPLE_TEXT_OUTPUT_PROTOCOL *This, UINTN Attribute);
	EFI_STATUS (EFIAPI *ClearScreen)(EFI_SIMPLE_TEXT_OUTPUT_PROTOCOL *This);
	EFI_STATUS (EFIAPI *SetCursorPosition)(EFI_SIMPLE_TEXT_OUTPUT_PROTOCOL *This, UINTN Column, UINTN Row);
	EFI_STATUS (EFIAPI *EnableCursor)(EFI_SIMPLE_TEXT_OUTPUT_PROTOCOL *This, BOOLEAN Visible);
	VOID *Mode;
};

/* Memory types */
typedef enum {
	EfiReservedMemoryType = 0,
	EfiLoaderCode = 1,
	EfiLoaderData = 2,
	EfiBootServicesCode = 3,
	EfiBootServicesData = 4,
	EfiRuntimeServicesCode = 5,
	EfiRuntimeServicesData = 6,
	EfiConventionalMemory = 7,
	EfiUnusableMemory = 8,
	EfiACPIReclaimMemory = 9,
	EfiACPIMemoryNVS = 10,
	EfiMemoryMappedIO = 11,
	EfiMemoryMappedIOPortSpace = 12,
	EfiPalCode = 13,
	EfiPersistentMemory = 14,
	EfiMaxMemoryType
} EFI_MEMORY_TYPE;

typedef enum {
	AllocateAnyPages = 0,
	AllocateMaxAddress = 1,
	AllocateAddress = 2,
	MaxAllocateType
} EFI_ALLOCATE_TYPE;

typedef struct {
	UINT32               Type;
	UINT32               Pad;
	EFI_PHYSICAL_ADDRESS PhysicalStart;
	EFI_VIRTUAL_ADDRESS  VirtualStart;
	UINT64               NumberOfPages;
	UINT64               Attribute;
} EFI_MEMORY_DESCRIPTOR;

typedef enum {
	EfiResetCold = 0,
	EfiResetWarm = 1,
	EfiResetShutdown = 2,
	EfiResetPlatformSpecific = 3
} EFI_RESET_TYPE;

/* Device Path */
typedef struct __attribute__((packed)) {
	UINT8  Type;
	UINT8  SubType;
	UINT8  Length[2];
} EFI_DEVICE_PATH_PROTOCOL;

#define END_DEVICE_PATH_TYPE             0x7F
#define END_ENTIRE_DEVICE_PATH_SUBTYPE   0xFF
#define MEDIA_DEVICE_PATH                0x04
#define MEDIA_FILEPATH_DP                0x04

/* Runtime Services */
typedef struct {
	EFI_TABLE_HEADER Hdr;
	VOID *GetTime;
	VOID *SetTime;
	VOID *GetWakeupTime;
	VOID *SetWakeupTime;
	VOID *SetVirtualAddressMap;
	VOID *ConvertPointer;
	VOID *GetVariable;
	VOID *GetNextVariableName;
	VOID *SetVariable;
	VOID *GetNextHighMonotonicCount;
	VOID (EFIAPI *ResetSystem)(EFI_RESET_TYPE ResetType, EFI_STATUS ResetStatus, UINTN DataSize, VOID *ResetData);
} EFI_RUNTIME_SERVICES;

/* Boot Services */
typedef struct {
	EFI_TABLE_HEADER Hdr;
	/* Task Priority Services */
	VOID *RaiseTPL;                                                                 /* 0x18 */
	VOID *RestoreTPL;                                                               /* 0x1C */
	/* Memory Services */
	EFI_STATUS (EFIAPI *AllocatePages)(EFI_ALLOCATE_TYPE Type, EFI_MEMORY_TYPE MemoryType, UINTN Pages, EFI_PHYSICAL_ADDRESS *Memory); /* 0x20 */
	EFI_STATUS (EFIAPI *FreePages)(EFI_PHYSICAL_ADDRESS Memory, UINTN Pages);       /* 0x24 */
	EFI_STATUS (EFIAPI *GetMemoryMap)(UINTN *MemoryMapSize, EFI_MEMORY_DESCRIPTOR *MemoryMap, UINTN *MapKey, UINTN *DescriptorSize, UINT32 *DescriptorVersion); /* 0x28 */
	EFI_STATUS (EFIAPI *AllocatePool)(EFI_MEMORY_TYPE PoolType, UINTN Size, VOID **Buffer); /* 0x2C */
	EFI_STATUS (EFIAPI *FreePool)(VOID *Buffer);                                    /* 0x30 */
	/* Event & Timer Services */
	VOID *CreateEvent;                                                              /* 0x34 */
	VOID *SetTimer;                                                                 /* 0x38 */
	VOID *WaitForEvent;                                                             /* 0x3C */
	VOID *SignalEvent;                                                              /* 0x40 */
	VOID *CloseEvent;                                                               /* 0x44 */
	VOID *CheckEvent;                                                               /* 0x48 */
	/* Protocol Handler Services */
	VOID *InstallProtocolInterface;                                                 /* 0x4C */
	VOID *ReinstallProtocolInterface;                                               /* 0x50 */
	VOID *UninstallProtocolInterface;                                               /* 0x54 */
	EFI_STATUS (EFIAPI *HandleProtocol)(EFI_HANDLE Handle, EFI_GUID *Protocol, VOID **Interface); /* 0x58 */
	VOID *Reserved;                                                                 /* 0x5C */
	VOID *RegisterProtocolNotify;                                                   /* 0x60 */
	VOID *LocateHandle;                                                             /* 0x64 */
	VOID *LocateDevicePath;                                                         /* 0x68 */
	VOID *InstallConfigurationTable;                                                /* 0x6C */
	/* Image Services */
	EFI_STATUS (EFIAPI *LoadImage)(BOOLEAN BootPolicy, EFI_HANDLE ParentImageHandle, EFI_DEVICE_PATH_PROTOCOL *DevicePath, VOID *SourceBuffer, UINTN SourceSize, EFI_HANDLE *ImageHandle); /* 0x70 */
	EFI_STATUS (EFIAPI *StartImage)(EFI_HANDLE ImageHandle, UINTN *ExitDataSize, CHAR16 **ExitData); /* 0x74 */
	VOID *Exit;                                                                     /* 0x78 */
	VOID *UnloadImage;                                                              /* 0x7C */
	EFI_STATUS (EFIAPI *ExitBootServices)(EFI_HANDLE ImageHandle, UINTN MapKey);    /* 0x80 */
	/* Misc Services */
	VOID *GetNextMonotonicCount;                                                    /* 0x84 */
	EFI_STATUS (EFIAPI *Stall)(UINTN Microseconds);                                 /* 0x88 */
	EFI_STATUS (EFIAPI *SetWatchdogTimer)(UINTN Timeout, UINT64 WatchdogCode, UINTN DataSize, CHAR16 *WatchdogData); /* 0x8C */
	/* DriverSupport Services */
	VOID *ConnectController;                                                        /* 0x90 */
	VOID *DisconnectController;                                                     /* 0x94 */
	/* Open and Close Protocol Services */
	VOID *OpenProtocol;                                                             /* 0x98 */
	VOID *CloseProtocol;                                                            /* 0x9C */
	VOID *OpenProtocolInformation;                                                  /* 0xA0 */
	/* Library Services */
	VOID *ProtocolsPerHandle;                                                       /* 0xA4 */
	EFI_STATUS (EFIAPI *LocateHandleBuffer)(UINTN SearchType, EFI_GUID *Protocol, VOID *SearchKey, UINTN *NoHandles, EFI_HANDLE **Buffer); /* 0xA8 */
	EFI_STATUS (EFIAPI *LocateProtocol)(EFI_GUID *Protocol, VOID *Registration, VOID **Interface); /* 0xAC */
} EFI_BOOT_SERVICES;

/* System Table */
typedef struct {
	EFI_TABLE_HEADER                Hdr;
	CHAR16                         *FirmwareVendor;
	UINT32                          FirmwareRevision;
	EFI_HANDLE                      ConsoleInHandle;
	EFI_SIMPLE_TEXT_INPUT_PROTOCOL *ConIn;
	EFI_HANDLE                      ConsoleOutHandle;
	EFI_SIMPLE_TEXT_OUTPUT_PROTOCOL *ConOut;
	EFI_HANDLE                      StandardErrorHandle;
	EFI_SIMPLE_TEXT_OUTPUT_PROTOCOL *StdErr;
	EFI_RUNTIME_SERVICES           *RuntimeServices;
	EFI_BOOT_SERVICES              *BootServices;
	UINTN                           NumberOfTableEntries;
	VOID                           *ConfigurationTable;
} EFI_SYSTEM_TABLE;

/* Compile-time offset checks verified against live RM-875 batt.efi disassembly */
_Static_assert(offsetof(EFI_SYSTEM_TABLE, ConOut) == 0x2C, "ConOut offset mismatch");
_Static_assert(offsetof(EFI_SYSTEM_TABLE, RuntimeServices) == 0x38, "RuntimeServices offset mismatch");
_Static_assert(offsetof(EFI_SYSTEM_TABLE, BootServices) == 0x3C, "BootServices offset mismatch");
_Static_assert(offsetof(EFI_BOOT_SERVICES, LocateHandleBuffer) == 0xA8, "LocateHandleBuffer offset mismatch");
_Static_assert(offsetof(EFI_BOOT_SERVICES, LocateProtocol) == 0xAC, "LocateProtocol offset mismatch");
_Static_assert(offsetof(EFI_BOOT_SERVICES, ExitBootServices) == 0x80, "ExitBootServices offset mismatch");
_Static_assert(offsetof(EFI_BOOT_SERVICES, SetWatchdogTimer) == 0x8C, "SetWatchdogTimer offset mismatch");
_Static_assert(offsetof(EFI_RUNTIME_SERVICES, ResetSystem) == 0x40, "ResetSystem offset mismatch");

/* Loaded Image Protocol */
typedef struct {
	UINT32                    Revision;
	EFI_HANDLE                ParentHandle;
	EFI_SYSTEM_TABLE         *SystemTable;
	EFI_HANDLE                DeviceHandle;
	EFI_DEVICE_PATH_PROTOCOL *FilePath;
	VOID                     *Reserved;
	UINT32                    LoadOptionsSize;
	VOID                     *LoadOptions;
	VOID                     *ImageBase;
	UINT32                    Pad;
	UINT64                    ImageSize;
} EFI_LOADED_IMAGE_PROTOCOL;

/* Graphics Output Protocol (GOP) */
typedef enum {
	PixelRedGreenBlueReserved8BitPerColor = 0,
	PixelBlueGreenRedReserved8BitPerColor = 1,
	PixelBitMask = 2,
	PixelBltOnly = 3,
	PixelFormatMax
} EFI_GRAPHICS_PIXEL_FORMAT;

typedef struct {
	UINT32 RedMask;
	UINT32 GreenMask;
	UINT32 BlueMask;
	UINT32 ReservedMask;
} EFI_PIXEL_BITMASK;

typedef struct {
	UINT32                    Version;
	UINT32                    HorizontalResolution;
	UINT32                    VerticalResolution;
	EFI_GRAPHICS_PIXEL_FORMAT PixelFormat;
	EFI_PIXEL_BITMASK         PixelInformation;
	UINT32                    PixelsPerScanLine;
} EFI_GRAPHICS_OUTPUT_MODE_INFORMATION;

typedef struct {
	UINT32                                MaxMode;
	UINT32                                Mode;
	EFI_GRAPHICS_OUTPUT_MODE_INFORMATION *Info;
	UINTN                                 SizeOfInfo;
	EFI_PHYSICAL_ADDRESS                  FrameBufferBase;
	UINTN                                 FrameBufferSize;
} EFI_GRAPHICS_OUTPUT_PROTOCOL_MODE;

_Static_assert(offsetof(EFI_GRAPHICS_OUTPUT_PROTOCOL_MODE, FrameBufferBase) == 0x10, "FBBase offset mismatch");
_Static_assert(offsetof(EFI_GRAPHICS_OUTPUT_PROTOCOL_MODE, FrameBufferSize) == 0x18, "FBSize offset mismatch");

typedef struct _EFI_GRAPHICS_OUTPUT_PROTOCOL EFI_GRAPHICS_OUTPUT_PROTOCOL;
struct _EFI_GRAPHICS_OUTPUT_PROTOCOL {
	VOID *QueryMode;
	VOID *SetMode;
	VOID *Blt;
	EFI_GRAPHICS_OUTPUT_PROTOCOL_MODE *Mode;
};

/* Simple File System & File Protocol */
#define EFI_FILE_MODE_READ   0x0000000000000001ULL
#define EFI_FILE_MODE_WRITE  0x0000000000000002ULL
#define EFI_FILE_MODE_CREATE 0x8000000000000000ULL

typedef struct _EFI_FILE_PROTOCOL EFI_FILE_PROTOCOL;
struct _EFI_FILE_PROTOCOL {
	UINT64 Revision;
	EFI_STATUS (EFIAPI *Open)(EFI_FILE_PROTOCOL *This, EFI_FILE_PROTOCOL **NewHandle, CHAR16 *FileName, UINT64 OpenMode, UINT64 Attributes);
	EFI_STATUS (EFIAPI *Close)(EFI_FILE_PROTOCOL *This);
	EFI_STATUS (EFIAPI *Delete)(EFI_FILE_PROTOCOL *This);
	EFI_STATUS (EFIAPI *Read)(EFI_FILE_PROTOCOL *This, UINTN *BufferSize, VOID *Buffer);
	EFI_STATUS (EFIAPI *Write)(EFI_FILE_PROTOCOL *This, UINTN *BufferSize, VOID *Buffer);
	EFI_STATUS (EFIAPI *GetPosition)(EFI_FILE_PROTOCOL *This, UINT64 *Position);
	EFI_STATUS (EFIAPI *SetPosition)(EFI_FILE_PROTOCOL *This, UINT64 Position);
	EFI_STATUS (EFIAPI *GetInfo)(EFI_FILE_PROTOCOL *This, EFI_GUID *InformationType, UINTN *BufferSize, VOID *Buffer);
	EFI_STATUS (EFIAPI *SetInfo)(EFI_FILE_PROTOCOL *This, EFI_GUID *InformationType, UINTN BufferSize, VOID *Buffer);
	EFI_STATUS (EFIAPI *Flush)(EFI_FILE_PROTOCOL *This);
};

typedef struct {
	UINT64   Size;
	UINT64   FileSize;
	UINT64   PhysicalSize;
	EFI_TIME CreateTime;
	EFI_TIME LastAccessTime;
	EFI_TIME ModificationTime;
	UINT64   Attribute;
	CHAR16   FileName[1];
} EFI_FILE_INFO;

_Static_assert(offsetof(EFI_FILE_INFO, FileSize) == 0x08, "FileSize offset mismatch");
_Static_assert(offsetof(EFI_FILE_INFO, Attribute) == 0x48, "Attribute offset mismatch");

typedef struct _EFI_SIMPLE_FILE_SYSTEM_PROTOCOL EFI_SIMPLE_FILE_SYSTEM_PROTOCOL;
struct _EFI_SIMPLE_FILE_SYSTEM_PROTOCOL {
	UINT64 Revision;
	EFI_STATUS (EFIAPI *OpenVolume)(EFI_SIMPLE_FILE_SYSTEM_PROTOCOL *This, EFI_FILE_PROTOCOL **Root);
};

/* Standard UEFI GUIDs */
static const EFI_GUID gEfiLoadedImageProtocolGuid =
	{ 0x5B1B31A1, 0x9562, 0x11D2, { 0x8E, 0x3F, 0x00, 0xA0, 0xC9, 0x69, 0x72, 0x3B } };

static const EFI_GUID gEfiDevicePathProtocolGuid =
	{ 0x09576E91, 0x6D3F, 0x11D2, { 0x8E, 0x39, 0x00, 0xA0, 0xC9, 0x69, 0x72, 0x3B } };

static const EFI_GUID gEfiGraphicsOutputProtocolGuid =
	{ 0x9042A9DE, 0x23DC, 0x4A38, { 0x96, 0xFB, 0x7A, 0xDE, 0xD0, 0x80, 0x51, 0x6A } };

static const EFI_GUID gEfiSimpleFileSystemProtocolGuid =
	{ 0x964E5B22, 0x6459, 0x11D2, { 0x8E, 0x39, 0x00, 0xA0, 0xC9, 0x69, 0x72, 0x3B } };

static const EFI_GUID gEfiFileInfoGuid =
	{ 0x09576E92, 0x6D3F, 0x11D2, { 0x8E, 0x39, 0x00, 0xA0, 0xC9, 0x69, 0x72, 0x3B } };

#endif /* LUMIA_EFI_H */
