// license:BSD-3-Clause

// VPMU's stand-in for FTDI's D2XX library (ftd2xx.dll), as P-ROC software calls it.
//
// A P-ROC or P3-ROC reaches its host through an FTDI USB FIFO chip, which libpinproc opens with FTDI's D2XX
// library on Windows. VPMU's ftd2xx.dll answers those calls with one device whose bytes go to VPMU's P-ROC model
// (src/proc) over a local link, so a game's own libpinproc and pypinproc run unchanged. This header declares the
// calls the way FTDI's programmer's guide documents them, so P-ROC software builds against it as it would against
// FTDI's; it is not FTDI's header.

#ifndef VPMU_FTD2XX_H
#define VPMU_FTD2XX_H

#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#define FTD2XX_API_CALL WINAPI
#else
#include <stdint.h>
typedef uint32_t DWORD;
typedef uint32_t ULONG;
typedef uint16_t USHORT;
typedef uint8_t UCHAR;
typedef void *PVOID;
typedef void *LPVOID;
typedef DWORD *LPDWORD;
typedef int BOOL;
#define FTD2XX_API_CALL
#endif

#ifdef FTD2XX_EXPORTS
#define FTD2XX_API __declspec(dllexport)
#elif defined(_WIN32)
#define FTD2XX_API __declspec(dllimport)
#else
#define FTD2XX_API
#endif

#ifdef __cplusplus
extern "C" {
#endif

typedef PVOID FT_HANDLE;
typedef ULONG FT_STATUS;

enum {
	FT_OK = 0,
	FT_INVALID_HANDLE = 1,
	FT_DEVICE_NOT_FOUND = 2,
	FT_DEVICE_NOT_OPENED = 3,
	FT_IO_ERROR = 4,
	FT_INSUFFICIENT_RESOURCES = 5,
	FT_INVALID_PARAMETER = 6,
	FT_INVALID_BAUD_RATE = 7,
	FT_OTHER_ERROR = 18,
	FT_NOT_SUPPORTED = 17,
};

// FT_OpenEx and FT_ListDevices flags
#define FT_OPEN_BY_SERIAL_NUMBER 1
#define FT_OPEN_BY_DESCRIPTION 2
#define FT_OPEN_BY_LOCATION 4
#define FT_LIST_NUMBER_ONLY 0x80000000
#define FT_LIST_BY_INDEX 0x40000000
#define FT_LIST_ALL 0x20000000

// FT_Purge
#define FT_PURGE_RX 1
#define FT_PURGE_TX 2

typedef struct _ft_device_list_info_node {
	ULONG Flags;
	ULONG Type;
	ULONG ID;
	DWORD LocId;
	char SerialNumber[16];
	char Description[64];
	FT_HANDLE ftHandle;
} FT_DEVICE_LIST_INFO_NODE;

FTD2XX_API FT_STATUS FTD2XX_API_CALL FT_ListDevices(PVOID pArg1, PVOID pArg2, DWORD Flags);
FTD2XX_API FT_STATUS FTD2XX_API_CALL FT_CreateDeviceInfoList(LPDWORD lpdwNumDevs);
FTD2XX_API FT_STATUS FTD2XX_API_CALL FT_GetDeviceInfoList(FT_DEVICE_LIST_INFO_NODE *pDest, LPDWORD lpdwNumDevs);
FTD2XX_API FT_STATUS FTD2XX_API_CALL FT_Open(int deviceNumber, FT_HANDLE *pHandle);
FTD2XX_API FT_STATUS FTD2XX_API_CALL FT_OpenEx(PVOID pArg1, DWORD Flags, FT_HANDLE *pHandle);
FTD2XX_API FT_STATUS FTD2XX_API_CALL FT_Close(FT_HANDLE ftHandle);
FTD2XX_API FT_STATUS FTD2XX_API_CALL FT_Read(FT_HANDLE ftHandle, LPVOID lpBuffer, DWORD dwBytesToRead, LPDWORD lpBytesReturned);
FTD2XX_API FT_STATUS FTD2XX_API_CALL FT_Write(FT_HANDLE ftHandle, LPVOID lpBuffer, DWORD dwBytesToWrite, LPDWORD lpBytesWritten);
FTD2XX_API FT_STATUS FTD2XX_API_CALL FT_GetQueueStatus(FT_HANDLE ftHandle, DWORD *dwRxBytes);
FTD2XX_API FT_STATUS FTD2XX_API_CALL FT_GetStatus(FT_HANDLE ftHandle, DWORD *dwRxBytes, DWORD *dwTxBytes, DWORD *dwEventDWord);
FTD2XX_API FT_STATUS FTD2XX_API_CALL FT_SetBaudRate(FT_HANDLE ftHandle, ULONG BaudRate);
FTD2XX_API FT_STATUS FTD2XX_API_CALL FT_ResetDevice(FT_HANDLE ftHandle);
FTD2XX_API FT_STATUS FTD2XX_API_CALL FT_Purge(FT_HANDLE ftHandle, ULONG Mask);
FTD2XX_API FT_STATUS FTD2XX_API_CALL FT_SetTimeouts(FT_HANDLE ftHandle, ULONG ReadTimeout, ULONG WriteTimeout);
FTD2XX_API FT_STATUS FTD2XX_API_CALL FT_SetLatencyTimer(FT_HANDLE ftHandle, UCHAR ucLatency);
FTD2XX_API FT_STATUS FTD2XX_API_CALL FT_GetLatencyTimer(FT_HANDLE ftHandle, UCHAR *pucLatency);
FTD2XX_API FT_STATUS FTD2XX_API_CALL FT_SetUSBParameters(FT_HANDLE ftHandle, ULONG ulInTransferSize, ULONG ulOutTransferSize);
FTD2XX_API FT_STATUS FTD2XX_API_CALL FT_SetBitMode(FT_HANDLE ftHandle, UCHAR ucMask, UCHAR ucEnable);
FTD2XX_API FT_STATUS FTD2XX_API_CALL FT_SetFlowControl(FT_HANDLE ftHandle, USHORT FlowControl, UCHAR XonChar, UCHAR XoffChar);

#ifdef __cplusplus
}
#endif

#endif
