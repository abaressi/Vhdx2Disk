#include "StdAfx.h"
#include <winioctl.h>
#include <virtdisk.h>

#pragma comment(lib, "VirtDisk.lib")

#include "Trace.h"
#include "VhdToDisk.h"
#include "resource.h"

CVhdToDisk::CVhdToDisk(void)
{
	m_hVhdFile = NULL;
	m_hPhysicalDrive = NULL;
	m_isVhdx = FALSE;

	ZeroMemory(&m_Foot, sizeof(VHD_FOOTER));
	ZeroMemory(&m_Dyn, sizeof(VHD_DYNAMIC));
}

CVhdToDisk::CVhdToDisk(LPWSTR sPath)
{
	m_hVhdFile = NULL;
	m_hPhysicalDrive = NULL;
	m_isVhdx = FALSE;

	ZeroMemory(&m_Foot, sizeof(VHD_FOOTER));
	ZeroMemory(&m_Dyn, sizeof(VHD_DYNAMIC));

	m_isVhdx = (wcsrchr(sPath, L'.') && _wcsicmp(wcsrchr(sPath, L'.'), L".vhdx") == 0);
	if(m_isVhdx) return;
	if(!OpenVhdFile(sPath))
		return;

	if(!ReadFooter())
		return;

	if(!ReadDynHeader())
		return;
}


CVhdToDisk::~CVhdToDisk(void)
{
	if(m_hVhdFile)
		CloseVhdFile();

	if(m_hPhysicalDrive)
		ClosePhysicalDrive();
}

BOOL CVhdToDisk::OpenVhdFile(LPWSTR sPath)
{
	m_hVhdFile = CreateFile(sPath
		, GENERIC_READ
		, FILE_SHARE_READ
		, NULL
		, OPEN_EXISTING
		, FILE_ATTRIBUTE_NORMAL
		, NULL);

	if(m_hVhdFile == INVALID_HANDLE_VALUE) return FALSE;

	return TRUE;
}

BOOL CVhdToDisk::CloseVhdFile()
{
	BOOL bReturn = TRUE;

	if(m_hVhdFile != INVALID_HANDLE_VALUE)
		bReturn = CloseHandle(m_hVhdFile);

	m_hVhdFile = NULL;

	return bReturn;
}

BOOL CVhdToDisk::OpenPhysicalDrive(LPWSTR sDrive)
{
	m_hPhysicalDrive = CreateFile(sDrive
		, GENERIC_WRITE
		, 0
		, NULL
		, OPEN_EXISTING
		, FILE_FLAG_WRITE_THROUGH | FILE_FLAG_NO_BUFFERING
		, NULL);

	if(m_hPhysicalDrive == INVALID_HANDLE_VALUE) return FALSE;

	return TRUE;

}

BOOL CVhdToDisk::ClosePhysicalDrive()
{
	BOOL bReturn = TRUE;

	if(m_hPhysicalDrive != INVALID_HANDLE_VALUE)
		bReturn = CloseHandle(m_hPhysicalDrive);

	m_hPhysicalDrive = NULL;

	return bReturn;
}

BOOL CVhdToDisk::ReadFooter()
{
	BOOL bReturn = FALSE;
	DWORD dwByteRead = 0;

	if(m_hVhdFile == INVALID_HANDLE_VALUE) return FALSE;

	bReturn = ReadFile(m_hVhdFile, &m_Foot, sizeof(VHD_FOOTER), &dwByteRead, 0);

	if(bReturn)
		bReturn = (sizeof(VHD_FOOTER) == dwByteRead);

	return bReturn;
}

BOOL CVhdToDisk::ReadDynHeader()
{
	BOOL bReturn = FALSE;
	DWORD dwByteRead = 0;
	LARGE_INTEGER filepointer;
	filepointer.QuadPart = 512;

	if(m_hVhdFile == INVALID_HANDLE_VALUE) return FALSE;

	SetFilePointerEx(m_hVhdFile, filepointer, NULL, FILE_BEGIN);

	bReturn = ReadFile(m_hVhdFile, &m_Dyn, sizeof(VHD_DYNAMIC), &dwByteRead, 0);

	if(bReturn)
		bReturn = (sizeof(VHD_DYNAMIC) == dwByteRead);

	return bReturn;
}

BOOL CVhdToDisk::ParseFirstSector(HWND hDlg)
{
	if(m_isVhdx) return PreviewVhdxPartitions(hDlg);
	BOOL bReturn = FALSE;
	DWORD dwBootSector = 0x00000000;
	DWORD dwByteRead = 0;
	WCHAR sTemp[64] = {0};

	LARGE_INTEGER filepointer;
	UINT32 blockBitmapSectorCount = (_byteswap_ulong(m_Dyn.blockSize) / 512 / 8 + 511) / 512;
	UINT32 sectorsPerBlock = _byteswap_ulong(m_Dyn.blockSize) / 512;
	UINT32 bats = _byteswap_ulong(m_Dyn.maxTableEntries);

	filepointer.QuadPart = _byteswap_uint64(m_Dyn.tableOffset);

	UINT8* bitmap = new UINT8[blockBitmapSectorCount * 512];
	if(!bitmap) goto clean;

	UINT32* bat = new UINT32[bats * 4];
	if(!bat) goto clean;

	BYTE* pBuff = new BYTE[512 * sectorsPerBlock];
	if(!pBuff) goto clean;


	if(!SetFilePointerEx(m_hVhdFile, filepointer, NULL, FILE_BEGIN))
	{
		TRACE("Failed to SetFilePointer(0x%08X, %lld, 0, FILE_BEGIN)\n", m_hVhdFile, filepointer.QuadPart);
		goto clean;
	}

	if(!ReadFile(m_hVhdFile, bat, bats * sizeof(*bat), &dwByteRead, 0))
	{
		TRACE("Failed to ReadFile(0x%08X, 0x%08X, %d,...) with error 0x%08X\n", m_hVhdFile, bat, bats * 4, GetLastError());

		goto clean;
	}

	UINT32 b = 0;
	UINT64 bo = _byteswap_ulong(bat[b]) * 512LL;

	filepointer.QuadPart = bo;

	bReturn = SetFilePointerEx(m_hVhdFile, filepointer, NULL, FILE_BEGIN);
	if(!bReturn) goto clean;

	bReturn = ReadFile(m_hVhdFile, bitmap, 512 * blockBitmapSectorCount, &dwByteRead, 0);
		if(!bReturn) goto clean;

	filepointer.QuadPart = bo + 512 * blockBitmapSectorCount;

	bReturn = SetFilePointerEx(m_hVhdFile, filepointer, NULL, FILE_BEGIN);
	if(!bReturn) goto clean;

	bReturn = ReadFile(m_hVhdFile, pBuff, 512 * sectorsPerBlock, &dwByteRead, 0);
	if(!bReturn) goto clean;

	dwBootSector = ((DWORD)pBuff[510]) << 8;
	dwBootSector += ((BYTE)pBuff[511]);

	int nItem = 0;

	ListView_DeleteAllItems(GetDlgItem(hDlg, IDC_LIST_VOLUME));

	if(dwBootSector == 0x000055AA)
	{
		int nPartitions = 1;
		DWORD dwOffset = 0x1be;
		HWND hwdListCtrl = GetDlgItem(hDlg, IDC_LIST_VOLUME);
		if(!hwdListCtrl) goto clean;
		while(dwOffset < 0x1fe)
		{
			if(pBuff[dwOffset + 4] != 0x00)
			{
				LVITEM item;
				item.mask = LVIF_TEXT;
				item.iItem = nItem;
				item.iSubItem = 0;
				if(pBuff[dwOffset] == 0x80 )
					item.pszText =  L"Y";
				else 
					item.pszText =  L"N";

				ListView_InsertItem(hwdListCtrl, &item);

				// TYPE (FS)
				if(pBuff[dwOffset + 4] == 0x07)
					wsprintf(sTemp, L"NTFS");
				else
					wsprintf(sTemp, L"0x%02X", pBuff[dwOffset + 4]);
				
				item.iSubItem = 1;
				item.pszText =  sTemp;
				item.cchTextMax = wcslen(sTemp) + 1;
				ListView_SetItem(hwdListCtrl, &item);

				wsprintf(sTemp, L"0x%02X%02X%02X%02X"
					, pBuff[dwOffset + 15]
				, pBuff[dwOffset + 14]
				, pBuff[dwOffset + 13]
				, pBuff[dwOffset + 12]);

				item.iSubItem = 2;
				item.pszText =  sTemp;
				item.cchTextMax = wcslen(sTemp) + 1;

				ListView_SetItem(hwdListCtrl, &item);

				// Cylinder-head-sector address of the first sector in the partition
				wsprintf(sTemp, L"0x%02X 0x%02X 0x%02X"
								, pBuff[dwOffset + 1]
								, pBuff[dwOffset + 2]
								, pBuff[dwOffset + 3]);

				item.mask = LVIF_TEXT;
				item.iItem = nItem;
				item.iSubItem = 3;
				item.pszText =  sTemp;
				item.cchTextMax = wcslen(sTemp) + 1;

				ListView_SetItem(hwdListCtrl, &item);


				wsprintf(sTemp, L"0x%02X 0x%02X 0x%02X"
								, pBuff[dwOffset + 5]
								, pBuff[dwOffset + 6]
								, pBuff[dwOffset + 7]);

				item.mask = LVIF_TEXT;
				item.iItem = nItem;
				item.iSubItem = 4;
				item.pszText =  sTemp;
				item.cchTextMax = wcslen(sTemp) + 1;
				ListView_SetItem(hwdListCtrl, &item);

				nItem++;
			}
			dwOffset+= 0x10;
		}
	}

clean:

	if(bitmap) delete[] bitmap;
	if(bat) delete[] bat;
	if(pBuff) delete[] pBuff;

	return bReturn;
}

BOOL CVhdToDisk::Dump(HWND phWnd)
{
	BOOL bReturn = FALSE;
	DWORD dwByteRead = 0;
	UINT32 emptySectors = 0;
	UINT32 usedSectors = 0;
	UINT32 usedZeroes = 0;
	
	LARGE_INTEGER filepointer;
	UINT32 blockBitmapSectorCount = (_byteswap_ulong(m_Dyn.blockSize) / 512 / 8 + 511) / 512;
	UINT32 sectorsPerBlock = _byteswap_ulong(m_Dyn.blockSize) / 512;
	UINT32 bats = _byteswap_ulong(m_Dyn.maxTableEntries);
	
	filepointer.QuadPart = _byteswap_uint64(m_Dyn.tableOffset);

	UINT8* bitmap = new UINT8[blockBitmapSectorCount * 512];
	if(!bitmap) goto clean;

	UINT32* bat = new UINT32[bats * 4];
	if(!bat) goto clean;
	
	char* pBuff = new char[512 * sectorsPerBlock];
	if(!pBuff) goto clean;

	
	if(!SetFilePointerEx(m_hVhdFile, filepointer, NULL, FILE_BEGIN))
	{
		TRACE("Failed to SetFilePointer(0x%08X, %lld, 0, FILE_BEGIN)\n", m_hVhdFile, filepointer.QuadPart);
		goto clean;
	}
	
	if(!ReadFile(m_hVhdFile, bat, bats * sizeof(*bat), &dwByteRead, 0))
	{
		TRACE("Failed to ReadFile(0x%08X, 0x%08X, %d,...) with error 0x%08X\n", m_hVhdFile, bat, bats * 4, GetLastError());
		
		goto clean;
	}

	SendMessage(phWnd, MYWM_UPDATE_STATUS, (WPARAM)L"Start dumping...", 0);
	SendMessage(GetDlgItem(phWnd, IDC_PROGRESS_DUMP), PBM_SETRANGE32, 0, (LPARAM)bats / 100);
		
	for(UINT32 b = 0; b < bats; b++)
	{
		if((b + 1) % 100 == 0)
		{
			WCHAR sText[256] = {0};
			wsprintf(sText, L"dumping blocks... %d/%d", b + 1, bats);

			SendMessage(phWnd, MYWM_UPDATE_STATUS, (WPARAM)sText, 0);
			SendMessage(GetDlgItem(phWnd, IDC_PROGRESS_DUMP), PBM_SETPOS, (LPARAM)(b + 1) / 100, 0);

		}

		
		if(_byteswap_ulong(bat[b]) == 0xFFFFFFFF)
		{
			emptySectors += sectorsPerBlock;
			continue;
		}

		UINT64 bo = _byteswap_ulong(bat[b]) * 512LL;

		filepointer.QuadPart = bo;

		bReturn = SetFilePointerEx(m_hVhdFile, filepointer, NULL, FILE_BEGIN);
		if(!bReturn) goto clean;

		bReturn = ReadFile(m_hVhdFile, bitmap, 512 * blockBitmapSectorCount, &dwByteRead, 0);
		if(!bReturn) goto clean;

		UINT64 opos = 0xffffffffffffffffLL;

		filepointer.QuadPart = bo + 512 * blockBitmapSectorCount;

		bReturn = SetFilePointerEx(m_hVhdFile, filepointer, NULL, FILE_BEGIN);
		if(!bReturn) goto clean;

		bReturn = ReadFile(m_hVhdFile, pBuff, 512 * sectorsPerBlock, &dwByteRead, 0);
		if(!bReturn) goto clean;

		filepointer.QuadPart = (b * sectorsPerBlock ) * 512LL;

		TRACE("Writing at %lld\n", filepointer.QuadPart);

		SetFilePointerEx(m_hPhysicalDrive, filepointer, NULL, FILE_BEGIN);

		bReturn = WriteFile(m_hPhysicalDrive, pBuff, 512 * sectorsPerBlock, &dwByteRead, 0);
		if(!bReturn)
		{
			
			MessageBox(NULL
						, L"Can't write on physical drive. It's probably mounted.\n"
								L"You need to put it off line before to be able to write on it.\n"
								L"Microsoft choose this way for security reason...\n"
								L"It's nice for us and avoid to overwrite a non wanted drive." 
						, L"error"
						, 0);
			
			goto clean;
		}

/*
		for (s = 0; s < sectorsPerBlock; s++)
		{
			int empty = 1;
			for (k = 0; k < 512; k++)
			{
				if (pBuff[k + (512 * s)])
				{
					empty = 0;
					break;
				}
			}

			if ((bitmap[s/8] & (1<<(7-s%8))) == 0) 
			{
				emptySectors++;
				if (!empty) 
					TRACE("block %d, sector %d should be empty and isn't.\n", b, s);

			}
			else
			{
				usedSectors++;
				if (empty)
					usedZeroes++;
				else
				{
					filepointer.QuadPart = (b * sectorsPerBlock + s) * 512LL;
					TRACE("Writing at %lld\n", filepointer.QuadPart);
					
					SetFilePointerEx(m_hPhysicalDrive, filepointer, NULL, FILE_BEGIN);

					WriteFile(m_hPhysicalDrive, pBuff + (s * 512), 512, &dwByteRead, 0);
					
				}
			}
		}
		*/
	}

clean:

	if(bitmap) delete[] bitmap;
	if(bat) delete[] bat;
	if(pBuff) delete[] pBuff;

	return bReturn;
}

BOOL CVhdToDisk::DumpVhdToDisk(const LPWSTR sPath, const LPWSTR sDrive, const HWND phWnd)
{
	if(wcsrchr(sPath, L'.') && _wcsicmp(wcsrchr(sPath, L'.'), L".vhdx") == 0)
		return DumpVhdxToDisk(sPath, sDrive, phWnd);
	BOOL bReturn = FALSE;

	if(m_hVhdFile == NULL)
	{
		bReturn = OpenVhdFile(sPath);
		if(!bReturn)
		{
			TRACE("Failed to open %s\n", sPath);
			goto exit;
		}
	}
	
	bReturn = OpenPhysicalDrive(sDrive);
	if(!bReturn)
	{
		TRACE("Failed to open physical drive: %S\n", sDrive);
		CloseVhdFile();
		goto exit;
	}
	

	bReturn = ReadFooter();
	if(!bReturn)
	{
		TRACE("Failed to read footer\n");
		goto clean;
	}

	bReturn = ReadDynHeader();
	if(!bReturn)
	{
		TRACE("Failed to read dynamic header\n");
		goto clean;
	}

	bReturn = Dump(phWnd);
	if(!bReturn)
	{
		TRACE("Failed to Dump\n");
		goto clean;
	}

clean:

	CloseVhdFile();
	ClosePhysicalDrive();

exit:
	return bReturn;
}
// VHDX path: attach read-only and copy the logical disk, including sparse zero blocks.
// This deliberately does not alter the legacy dynamic-VHD parser.
BOOL CVhdToDisk::DumpVhdxToDisk(const LPWSTR path, const LPWSTR drive, const HWND window)
{
    const GUID microsoftVendor = {
    0xEC984AEC, 0xA0F9, 0x47E9,
    { 0x90, 0x1F, 0x71, 0x41, 0x5A, 0x66, 0x34, 0x5B }
};

VIRTUAL_STORAGE_TYPE storage = {
    VIRTUAL_STORAGE_TYPE_DEVICE_VHDX,
    microsoftVendor
};
    OPEN_VIRTUAL_DISK_PARAMETERS op = {0};
    op.Version = OPEN_VIRTUAL_DISK_VERSION_1;
    HANDLE virtualDisk = INVALID_HANDLE_VALUE, source = INVALID_HANDLE_VALUE, target = INVALID_HANDLE_VALUE;
    BOOL success = FALSE;
    DWORD status = OpenVirtualDisk(&storage, path, VIRTUAL_DISK_ACCESS_ATTACH_RO | VIRTUAL_DISK_ACCESS_GET_INFO,
                                   OPEN_VIRTUAL_DISK_FLAG_NONE, &op, &virtualDisk);
    if(status != ERROR_SUCCESS) goto done;
    {
        ATTACH_VIRTUAL_DISK_PARAMETERS ap = {0};
        ap.Version = ATTACH_VIRTUAL_DISK_VERSION_1;
        status = AttachVirtualDisk(virtualDisk, NULL, ATTACH_VIRTUAL_DISK_FLAG_READ_ONLY | ATTACH_VIRTUAL_DISK_FLAG_NO_DRIVE_LETTER,
                                   0, &ap, NULL);
        if(status != ERROR_SUCCESS) goto done;
    }
    {
        WCHAR device[512] = {0};
        ULONG length = sizeof(device);
        status = GetVirtualDiskPhysicalPath(virtualDisk, &length, device);
        if(status != ERROR_SUCCESS) goto done;
        source = CreateFileW(device, GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE,
                             NULL, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, NULL);
        if(source == INVALID_HANDLE_VALUE) goto done;
    }
    {
        GET_LENGTH_INFORMATION srcLen = {0}, dstLen = {0};
        DWORD bytes = 0;
        if(!DeviceIoControl(source, IOCTL_DISK_GET_LENGTH_INFO, NULL, 0, &srcLen, sizeof(srcLen), &bytes, NULL)) goto done;
        target = CreateFileW(drive, GENERIC_READ | GENERIC_WRITE, 0, NULL, OPEN_EXISTING,
                             FILE_FLAG_WRITE_THROUGH, NULL);
        if(target == INVALID_HANDLE_VALUE) goto done;
        if(!DeviceIoControl(target, IOCTL_DISK_GET_LENGTH_INFO, NULL, 0, &dstLen, sizeof(dstLen), &bytes, NULL)) goto done;
        if(srcLen.Length.QuadPart <= 0 || srcLen.Length.QuadPart > dstLen.Length.QuadPart) {
            SendMessage(window, MYWM_UPDATE_STATUS, (WPARAM)L"Target disk is smaller than VHDX", 0);
            goto done;
        }
        // Fail closed when Windows cannot identify the boot/system disk.
        WCHAR windowsDir[MAX_PATH] = {0}, root[MAX_PATH] = {0}, volume[MAX_PATH] = {0};
        if(!GetWindowsDirectoryW(windowsDir, MAX_PATH) ||
           !GetVolumePathNameW(windowsDir, root, MAX_PATH) ||
           !GetVolumeNameForVolumeMountPointW(root, volume, MAX_PATH)) goto done;
        size_t n = wcslen(volume);
        if(n && volume[n-1] == L'\\') volume[n-1] = 0;
        HANDLE systemVolume = CreateFileW(volume, 0, FILE_SHARE_READ | FILE_SHARE_WRITE,
                                          NULL, OPEN_EXISTING, 0, NULL);
        if(systemVolume == INVALID_HANDLE_VALUE) goto done;
        BYTE extBuffer[sizeof(VOLUME_DISK_EXTENTS) + sizeof(DISK_EXTENT)*32] = {0};
        BOOL gotExtents = DeviceIoControl(systemVolume, IOCTL_VOLUME_GET_VOLUME_DISK_EXTENTS,
                                          NULL, 0, extBuffer, sizeof(extBuffer), &bytes, NULL);
        CloseHandle(systemVolume);
        if(!gotExtents) goto done;
        DWORD targetNumber = 0;
        if(swscanf_s(drive, L"\\\\.\\PhysicalDrive%lu", &targetNumber) != 1) goto done;
        VOLUME_DISK_EXTENTS *ext = (VOLUME_DISK_EXTENTS*)extBuffer;
        for(DWORD i=0; i<ext->NumberOfDiskExtents; ++i)
            if(ext->Extents[i].DiskNumber == targetNumber) {
                SendMessage(window, MYWM_UPDATE_STATUS, (WPARAM)L"Refusing to overwrite Windows system disk", 0);
                goto done;
            }
        const DWORD chunk = 1024*1024;
        BYTE *buffer = (BYTE*)VirtualAlloc(NULL, chunk, MEM_COMMIT | MEM_RESERVE, PAGE_READWRITE);
        if(!buffer) goto done;
        SendMessage(GetDlgItem(window, IDC_PROGRESS_DUMP), PBM_SETRANGE32, 0, 1000);
        LONGLONG copied = 0;
        success = TRUE;
        while(copied < srcLen.Length.QuadPart) {
            DWORD request = (DWORD)((srcLen.Length.QuadPart-copied) < chunk ? (srcLen.Length.QuadPart-copied) : chunk);
            DWORD read = 0, written = 0;
            if(!ReadFile(source, buffer, request, &read, NULL) || read != request ||
               !WriteFile(target, buffer, read, &written, NULL) || written != read) {success=FALSE;break;}
            copied += read;
            SendMessage(
    GetDlgItem(window, IDC_PROGRESS_DUMP),
    PBM_SETPOS,
    (WPARAM)(copied * 1000 / srcLen.Length.QuadPart),
    0
);
        }
        if(success && !FlushFileBuffers(target)) success=FALSE;
        VirtualFree(buffer, 0, MEM_RELEASE);
    }
done:
    if(target != INVALID_HANDLE_VALUE) CloseHandle(target);
    if(source != INVALID_HANDLE_VALUE) CloseHandle(source);
    if(virtualDisk != INVALID_HANDLE_VALUE) { DetachVirtualDisk(virtualDisk, DETACH_VIRTUAL_DISK_FLAG_NONE, 0); CloseHandle(virtualDisk); }
    return success;
}


// Read-only VHDX partition preview. Does not change full-disk restore semantics.
BOOL CVhdToDisk::PreviewVhdxPartitions(HWND hDlg)
{
    HWND list = GetDlgItem(hDlg, IDC_LIST_VOLUME);
    if (!list) return FALSE;
    ListView_DeleteAllItems(list);
    WCHAR path[MAX_PATH] = {0};
    GetDlgItemTextW(hDlg, IDC_EDIT_VHD_FILE, path, MAX_PATH);
    if (!path[0]) return FALSE;

    const GUID vendor = {0xEC984AEC,0xA0F9,0x47E9,{0x90,0x1F,0x71,0x41,0x5A,0x66,0x34,0x5B}};
    const GUID basicData = {0xEBD0A0A2,0xB9E5,0x4433,{0x87,0xC0,0x68,0xB6,0xB7,0x26,0x99,0xC7}};
    const GUID efiSystem = {0xC12A7328,0xF81F,0x11D2,{0xBA,0x4B,0x00,0xA0,0xC9,0x3E,0xC9,0x3B}};
    const GUID msr = {0xE3C9E316,0x0B5C,0x4DB8,{0x81,0x7D,0xF9,0x2D,0xF0,0x02,0x15,0xAE}};
    VIRTUAL_STORAGE_TYPE storage = {VIRTUAL_STORAGE_TYPE_DEVICE_VHDX, vendor};
    OPEN_VIRTUAL_DISK_PARAMETERS op = {0};
    op.Version = OPEN_VIRTUAL_DISK_VERSION_1;
    HANDLE vd = INVALID_HANDLE_VALUE;
    HANDLE disk = INVALID_HANDLE_VALUE;
    BYTE *layoutBuffer = NULL;
    BOOL attached = FALSE, ok = FALSE;
    DWORD err = OpenVirtualDisk(&storage, path, VIRTUAL_DISK_ACCESS_ATTACH_RO | VIRTUAL_DISK_ACCESS_GET_INFO,
                                OPEN_VIRTUAL_DISK_FLAG_NONE, &op, &vd);
    if (err != ERROR_SUCCESS) goto finish;
    {
        ATTACH_VIRTUAL_DISK_PARAMETERS ap = {0};
        ap.Version = ATTACH_VIRTUAL_DISK_VERSION_1;
        err = AttachVirtualDisk(vd, NULL, ATTACH_VIRTUAL_DISK_FLAG_READ_ONLY | ATTACH_VIRTUAL_DISK_FLAG_NO_DRIVE_LETTER,
                                0, &ap, NULL);
        if (err != ERROR_SUCCESS) goto finish;
        attached = TRUE;
    }
    {
        WCHAR device[512] = {0};
        ULONG length = sizeof(device);
        err = GetVirtualDiskPhysicalPath(vd, &length, device);
        if (err != ERROR_SUCCESS) goto finish;
        disk = CreateFileW(device, GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE,
                           NULL, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, NULL);
        if (disk == INVALID_HANDLE_VALUE) {err = GetLastError(); goto finish;}
    }
    {
        // Up to 128 partitions; reject truncated layouts instead of displaying partial results.
        const DWORD capacity = sizeof(DRIVE_LAYOUT_INFORMATION_EX) + 128 * sizeof(PARTITION_INFORMATION_EX);
        layoutBuffer = new BYTE[capacity];
        if (!layoutBuffer) {err = ERROR_OUTOFMEMORY; goto finish;}
        ZeroMemory(layoutBuffer, capacity);
        DWORD returned = 0;
        if (!DeviceIoControl(disk, IOCTL_DISK_GET_DRIVE_LAYOUT_EX, NULL, 0,
                             layoutBuffer, capacity, &returned, NULL)) {err = GetLastError(); goto finish;}
        DRIVE_LAYOUT_INFORMATION_EX *layout = (DRIVE_LAYOUT_INFORMATION_EX*)layoutBuffer;
        if (layout->PartitionCount > 128) {err = ERROR_INSUFFICIENT_BUFFER; goto finish;}
        int row = 0;
        for (DWORD i = 0; i < layout->PartitionCount; ++i) {
            PARTITION_INFORMATION_EX *part = &layout->PartitionEntry[i];
            if (part->PartitionLength.QuadPart <= 0) continue;
            WCHAR type[64] = {0}, start[64] = {0}, length[64] = {0};
            if (part->PartitionStyle == PARTITION_STYLE_GPT) {
                if (IsEqualGUID(part->Gpt.PartitionType, basicData))
                    wcscpy_s(type, 64, L"GPT Data");
                else if (IsEqualGUID(part->Gpt.PartitionType, efiSystem))
                    wcscpy_s(type, 64, L"EFI System");
                else if (IsEqualGUID(part->Gpt.PartitionType, msr))
                    wcscpy_s(type, 64, L"MSR");
                else wcscpy_s(type, 64, L"GPT Other");
            } else if (part->PartitionStyle == PARTITION_STYLE_MBR) {
                swprintf_s(type, 64, L"MBR 0x%02X", part->Mbr.PartitionType);
            } else wcscpy_s(type, 64, L"Unknown");
            swprintf_s(start, 64, L"%I64u MB", (ULONGLONG)part->StartingOffset.QuadPart / 1048576);
            swprintf_s(length, 64, L"%I64u MB", (ULONGLONG)part->PartitionLength.QuadPart / 1048576);
            LVITEMW item = {0};
            item.mask = LVIF_TEXT;
            item.iItem = row;
            item.pszText = (part->PartitionStyle == PARTITION_STYLE_MBR && part->Mbr.BootIndicator) ? L"Y" : L"N";
            int index = ListView_InsertItem(list, &item);
            if (index < 0) {err = ERROR_INVALID_DATA; goto finish;}
            ListView_SetItemText(list, index, 1, type);
            ListView_SetItemText(list, index, 2, start);
            ListView_SetItemText(list, index, 3, length);
            ListView_SetCheckState(list, index, TRUE);
            ++row;
        }
        ok = TRUE;
    }
finish:
    if (layoutBuffer) delete[] layoutBuffer;
    if (disk != INVALID_HANDLE_VALUE) CloseHandle(disk);
    if (attached) DetachVirtualDisk(vd, DETACH_VIRTUAL_DISK_FLAG_NONE, 0);
    if (vd != INVALID_HANDLE_VALUE) CloseHandle(vd);
    if (ok) SetDlgItemTextW(hDlg, IDC_STATIC_STATUS,
          L"VHDX partitions shown for reference; all partitions will be restored regardless of checkboxes.");
    else {
        ListView_DeleteAllItems(list);
        WCHAR message[160] = {0};
        swprintf_s(message, 160, L"VHDX preview unavailable (Windows error %lu). Full restore remains available.", err);
        SetDlgItemTextW(hDlg, IDC_STATIC_STATUS, message);
    }
    return ok;
}
