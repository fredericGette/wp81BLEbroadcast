// wp81BLEbroadcast.cpp : Defines the entry point for the console application.
//

#include "stdafx.h"

static HANDLE hEventCmdFinished = NULL;
static BOOL mainLoop_continue;
static volatile BOOL readLoop_continue;
static BYTE rat = 0x00; // Responding device address type = public

// Debug helper
void printBuffer2HexString(BYTE* buffer, size_t bufSize, BOOL isReceived, CHAR source)
{
	if (bufSize < 1)
	{
		return;
	}

	FILETIME SystemFileTime;
	BYTE *p = buffer;
	UINT i = 0;
	CHAR *temp = (CHAR*)malloc(1024);

	GetSystemTimeAsFileTime(&SystemFileTime);
	sprintf_s(temp, 1024, "%c%s%010u.%010u ", source, isReceived ? "=" : "<", SystemFileTime.dwHighDateTime, SystemFileTime.dwLowDateTime);

	for (; i<bufSize; i++)
	{
		sprintf_s(temp + 24 + i * 3, 1024 - 24 - i * 3, "%02X ", p[i]);
	}
	sprintf_s(temp + 24 + i * 3, 1024 - 24 - i * 3, "\n");
	printf("%s", temp);

	free(temp);
}

BOOL WINAPI consoleHandler(DWORD signal)
{
	switch (signal)
	{
	case CTRL_C_EVENT:
		printf("Terminating...\n");
		mainLoop_continue = FALSE;
		// Signal is handled - don't pass it on to the next handler.
		return TRUE;
	default:
		// Pass signal on to the next handler.
		return FALSE;
	}
}

void ExecuteWithCreateProcess(const char* commandLine) {
	STARTUPINFOA si;
	PROCESS_INFORMATION pi;

	ZeroMemory(&si, sizeof(si));
	si.cb = sizeof(si);
	// You can customize si to control how the new window looks (e.g., hidden, maximized)
	ZeroMemory(&pi, sizeof(pi));

	// Start the child process.
	if (!CreateProcessA(
		NULL,                 // lpApplicationName (NULL lets lpCommandLine specify the full path/name)
		(LPSTR)commandLine,   // lpCommandLine (e.g., "C:\\Path\\To\\App.exe arg1 arg2")
		NULL,                 // lpProcessAttributes
		NULL,                 // lpThreadAttributes
		FALSE,                // bInheritHandles
		0,                    // dwCreationFlags (Use CREATE_NEW_CONSOLE for a separate window)
		NULL,                 // lpEnvironment
		NULL,                 // lpCurrentDirectory
		&si,                  // lpStartupInfo
		&pi                   // lpProcessInformation
	))
	{
		printf("CreateProcess failed (%lu).\n", GetLastError());
		return;
	}

	// Wait until child process exits. (Optional: remove this if you want it to run in the background)
	WaitForSingleObject(pi.hProcess, INFINITE);

	// Close process and thread handles.
	CloseHandle(pi.hProcess);
	CloseHandle(pi.hThread);
}

int GetBatteryPercentage(void)
{
	SECURITY_ATTRIBUTES sa = { sizeof(SECURITY_ATTRIBUTES), NULL, TRUE };
	HANDLE hReadPipe, hWritePipe;
	STARTUPINFOA si = { sizeof(STARTUPINFOA) };
	PROCESS_INFORMATION pi = { 0 };
	char buffer[256];
	DWORD bytesRead;
	int percentage = -1;
	// Create a pipe for capturing stdout
	if (!CreatePipe(&hReadPipe, &hWritePipe, &sa, 0))
		return -1;
	// Prevent the read handle from being inherited
	SetHandleInformation(hReadPipe, HANDLE_FLAG_INHERIT, 0);
	// Set up the process to redirect stdout to our pipe
	si.dwFlags = STARTF_USESTDHANDLES | STARTF_USESHOWWINDOW;
	si.hStdOutput = hWritePipe;
	si.hStdError = hWritePipe;
	si.wShowWindow = SW_HIDE;
	// Launch the process
	if (CreateProcessA(NULL, "wp81powertool -q battery", NULL, NULL, TRUE,
		CREATE_NO_WINDOW, NULL, NULL, &si, &pi))
	{
		// Close the write end in the parent so ReadFile knows when to stop
		CloseHandle(hWritePipe);
		hWritePipe = NULL;
		// Read the output
		if (ReadFile(hReadPipe, buffer, sizeof(buffer) - 1, &bytesRead, NULL) && bytesRead > 0)
		{
			buffer[bytesRead] = '\0';
			// Parse: look for a number followed by '%'
			char *p = strstr(buffer, "%");
			if (p)
			{
				// Walk backwards to find the start of the number
				char *numStart = p - 1;
				while (numStart > buffer && numStart[-1] >= '0' && numStart[-1] <= '9')
					numStart--;
				percentage = atoi(numStart);
			}
		}
		WaitForSingleObject(pi.hProcess, 5000);
		CloseHandle(pi.hProcess);
		CloseHandle(pi.hThread);
	}
	if (hWritePipe) CloseHandle(hWritePipe);
	CloseHandle(hReadPipe);
	return percentage;
}

DWORD WINAPI readEvents(void* notUsed)
{
	HANDLE hciControlDeviceEvt;
	DWORD returned;
	BYTE* readEvent_inputBuffer;
	BYTE* readEvent_outputBuffer;
	BOOL success;

	hciControlDeviceEvt = CreateFileA("\\\\.\\wp81controldevice", GENERIC_WRITE, FILE_SHARE_WRITE, NULL, OPEN_EXISTING, 0, NULL);
	if (hciControlDeviceEvt == INVALID_HANDLE_VALUE)
	{
		printf("Failed to open wp81controldevice device! 0x%08X\n", GetLastError());
		return EXIT_FAILURE;
	}

	readEvent_inputBuffer = (BYTE*)malloc(4);
	readEvent_inputBuffer[0] = 0x04;
	readEvent_inputBuffer[1] = 0x00;
	readEvent_inputBuffer[2] = 0x00;
	readEvent_inputBuffer[3] = 0x00;

	readEvent_outputBuffer = (BYTE*)malloc(262);

	printf("Start listening to Events...\n");
	while (readLoop_continue)
	{
		success = DeviceIoControl(hciControlDeviceEvt, IOCTL_CONTROL_READ_HCI, readEvent_inputBuffer, 4, readEvent_outputBuffer, 262, &returned, NULL);
		if (success)
		{
			if (returned != 12 || readEvent_outputBuffer[5] != 0x13) // Don't print event "Number Of Completed Packets"
				printBuffer2HexString(readEvent_outputBuffer, returned, TRUE, 'e');

			if (returned == 11 && readEvent_outputBuffer[5] == 0x0E)
			{
				printf("Received: Command complete.\n");
				SetEvent(hEventCmdFinished);
			}
		}
		else
		{
			printf("Failed to send IOCTL_CONTROL_READ_HCI! 0x%X\n", GetLastError());
		}
	}

	free(readEvent_inputBuffer);
	free(readEvent_outputBuffer);
	CloseHandle(hciControlDeviceEvt);

	return 0;
}

BOOL setAdvertisingData(HANDLE hciControlDeviceCmd, BYTE* cmd_inputBuffer, BYTE* cmd_outputBuffer)
{
	BOOL success;
	DWORD returned;
	int i;

	// ---- LE Set Advertising Data: announce Battery Service UUID 0x180F ----
	printf("Sending LE Set Advertising Data Command...\n");
	i = 0;
	cmd_inputBuffer[i++] = 0x23; // Length of the IOCTL message
	cmd_inputBuffer[i++] = 0x00;
	cmd_inputBuffer[i++] = 0x00;
	cmd_inputBuffer[i++] = 0x00;
	cmd_inputBuffer[i++] = 0x01; // Command
	cmd_inputBuffer[i++] = 0x08; // OGF 0x08, OCF 0x0008
	cmd_inputBuffer[i++] = 0x20;
	cmd_inputBuffer[i++] = 0x20; // Parameter Total Length (always 32 bytes, zero-padded)
	cmd_inputBuffer[i++] = 0x0C; // Advertising_Data_Length (12 bytes of actual data below)

								 // AD Structure 1: Flags
	cmd_inputBuffer[i++] = 0x02; // Length
	cmd_inputBuffer[i++] = 0x01; // Type: Flags
	cmd_inputBuffer[i++] = 0x06; // LE General Discoverable + BR/EDR Not Supported

								 // AD Structure 2: 16-bit Service UUID (Battery Service 0x180F)
	cmd_inputBuffer[i++] = 0x03; // Length
	cmd_inputBuffer[i++] = 0x03; // Type: Complete List of 16-bit UUIDs
	cmd_inputBuffer[i++] = 0x0F; // UUID 0x180F low byte
	cmd_inputBuffer[i++] = 0x18; // UUID 0x180F high byte

								 // AD Structure 3: Service Data (Battery Level value embedded here)
								 // This lets sniffers/apps see the battery % directly in the advert
	int pct = GetBatteryPercentage();
	cmd_inputBuffer[i++] = 0x04; // Length
	cmd_inputBuffer[i++] = 0x16; // Type: Service Data - 16-bit UUID
	cmd_inputBuffer[i++] = 0x0F; // UUID 0x180F low byte
	cmd_inputBuffer[i++] = 0x18; // UUID 0x180F high byte
	cmd_inputBuffer[i++] = (BYTE)(pct & 0xFF); // Battery Level (0–100)

											   // Zero-pad remaining bytes to fill 32 bytes of Advertising_Data
	while (i < 8 + 32) cmd_inputBuffer[i++] = 0x00;
	printBuffer2HexString(cmd_inputBuffer, i, FALSE, 'c');
	ResetEvent(hEventCmdFinished);
	success = DeviceIoControl(hciControlDeviceCmd, IOCTL_CONTROL_WRITE_HCI, cmd_inputBuffer, i, cmd_outputBuffer, 4, &returned, NULL);
	if (!success)
	{
		printf("Failed to send DeviceIoControl! 0x%08X\n", GetLastError());
		return FALSE;
	}
	else
	{
		printf("Set Advertising Data sent.\n");
		printBuffer2HexString(cmd_outputBuffer, returned, TRUE, 'c');
	}

	printf("Waiting for the end of the Set Advertising Data command...\n");
	WaitForSingleObject(hEventCmdFinished, 1000);

	return TRUE;
}

int main()
{
	BYTE* cmd_inputBuffer;
	BYTE* cmd_outputBuffer;
	BOOL success;
	DWORD returned;
	HANDLE hciControlDeviceCmd;
	HANDLE hThreadEvent;
	int i;
	int result = EXIT_FAILURE;
	DWORD lastUpdate;

	mainLoop_continue = TRUE;
	SetConsoleCtrlHandler(consoleHandler, TRUE);

	cmd_inputBuffer = (BYTE*)malloc(1024);
	cmd_outputBuffer = (BYTE*)malloc(1024);
	readLoop_continue = TRUE;

	ExecuteWithCreateProcess("sc start wp81controldevice");
	ExecuteWithCreateProcess("wp81powertool.exe -b on");

	hciControlDeviceCmd = CreateFileA("\\\\.\\wp81controldevice", GENERIC_WRITE, FILE_SHARE_WRITE, NULL, OPEN_EXISTING, 0, NULL);
	if (hciControlDeviceCmd == INVALID_HANDLE_VALUE)
	{
		printf("Failed to open wp81controldevice device! 0x%08X\n", GetLastError());
		return EXIT_FAILURE;
	}

	cmd_inputBuffer[0] = 1; // Block IOCTL_BTHX_WRITE_HCI and IOCTL_BTHX_READ_HCI coming from the Windows Bluetooth stack.
	success = DeviceIoControl(hciControlDeviceCmd, IOCTL_CONTROL_CMD, cmd_inputBuffer, 1, NULL, 0, &returned, NULL);
	if (!success)
	{
		printf("Failed to send DeviceIoControl! 0x%08X\n", GetLastError());
		printf("Check Bluetooth is enabled.\n");
		return EXIT_FAILURE;
	}

	// Want to execute only one command at a time
	hEventCmdFinished = CreateEventW(
		NULL,
		TRUE,	// manually reset
		FALSE,	// initial state: nonsignaled
		L"WP81_CMD_IN_PROGRESS"
	);

	// Start "read events" thread
	hThreadEvent = CreateThread(NULL, 0, readEvents, NULL, 0, NULL);

	printf("Sending Reset command...\n");
	i = 0;
	cmd_inputBuffer[i++] = 0x03; // Length of the IOCTL message
	cmd_inputBuffer[i++] = 0x00;
	cmd_inputBuffer[i++] = 0x00;
	cmd_inputBuffer[i++] = 0x00;
	cmd_inputBuffer[i++] = 0x01; // Command
	cmd_inputBuffer[i++] = 0x03; // OGF 0x03, OCF 0x0003
	cmd_inputBuffer[i++] = 0x0C; // The OGF occupies the upper 6 bits of the Opcode, while the OCF occupies the remaining 10 bits.
	cmd_inputBuffer[i++] = 0x00; // Parameter Total Length
	printBuffer2HexString(cmd_inputBuffer, i, FALSE, 'c');
	ResetEvent(hEventCmdFinished);
	success = DeviceIoControl(hciControlDeviceCmd, IOCTL_CONTROL_WRITE_HCI, cmd_inputBuffer, i, cmd_outputBuffer, 4, &returned, NULL);
	if (!success)
	{
		printf("Failed to send DeviceIoControl! 0x%08X\n", GetLastError());
		goto exit;
	}
	else
	{
		printf("Reset sent.\n");
		printBuffer2HexString(cmd_outputBuffer, returned, TRUE, 'c');
	}

	printf("Waiting for the end of the Reset command...\n");
	WaitForSingleObject(hEventCmdFinished, 1000);

	printf("Sending LE Set Advertising Parameters Command...\n");
	i = 0;
	cmd_inputBuffer[i++] = 0x11; // Length of the IOCTL message
	cmd_inputBuffer[i++] = 0x00;
	cmd_inputBuffer[i++] = 0x00;
	cmd_inputBuffer[i++] = 0x00;
	cmd_inputBuffer[i++] = 0x01; // Command
	cmd_inputBuffer[i++] = 0x06; // OGF 0x08, OCF 0x0006
	cmd_inputBuffer[i++] = 0x20; // 
	cmd_inputBuffer[i++] = 0x0F; // Parameter Total Length
	cmd_inputBuffer[i++] = 0x40; // Advertising_Interval_Min = 0x0640 = 1000ms
	cmd_inputBuffer[i++] = 0x06;
	cmd_inputBuffer[i++] = 0x40; // Advertising_Interval_Max = 0x0640 = 1000ms
	cmd_inputBuffer[i++] = 0x06;
	cmd_inputBuffer[i++] = 0x02; // Advertising_Type ADV_SCAN_IND
	cmd_inputBuffer[i++] = rat; // Own_Address_Type
	cmd_inputBuffer[i++] = 0x00; // Direct_Address_Type
	cmd_inputBuffer[i++] = 0x00; // Direct_Address
	cmd_inputBuffer[i++] = 0x00; //
	cmd_inputBuffer[i++] = 0x00; //
	cmd_inputBuffer[i++] = 0x00; //
	cmd_inputBuffer[i++] = 0x00; //
	cmd_inputBuffer[i++] = 0x00; //
	cmd_inputBuffer[i++] = 0x07; // Advertising_Channel_Map channels 37 + 38 + 39 (all)
	cmd_inputBuffer[i++] = 0x00; // Advertising_Filter_Policy No filtering
	printBuffer2HexString(cmd_inputBuffer, i, FALSE, 'c');
	ResetEvent(hEventCmdFinished);
	success = DeviceIoControl(hciControlDeviceCmd, IOCTL_CONTROL_WRITE_HCI, cmd_inputBuffer, i, cmd_outputBuffer, 4, &returned, NULL);
	if (!success)
	{
		printf("Failed to send DeviceIoControl! 0x%08X\n", GetLastError());
		goto exit;
	}
	else
	{
		printf("Set Advertising Parameters sent.\n");
		printBuffer2HexString(cmd_outputBuffer, returned, TRUE, 'c');
	}

	printf("Waiting for the end of the Set Advertising Parameters command...\n");
	WaitForSingleObject(hEventCmdFinished, 1000);

	if (!setAdvertisingData(hciControlDeviceCmd, cmd_inputBuffer, cmd_outputBuffer))
	{
		goto exit;
	}

	printf("Sending LE Set Scan Response Data Command...\n");
	i = 0;
	cmd_inputBuffer[i++] = 0x23; // IOCTL message length
	cmd_inputBuffer[i++] = 0x00;
	cmd_inputBuffer[i++] = 0x00;
	cmd_inputBuffer[i++] = 0x00;
	cmd_inputBuffer[i++] = 0x01; // Command
	cmd_inputBuffer[i++] = 0x09; // OCF 0x0009 (LE Set Scan Response Data)
	cmd_inputBuffer[i++] = 0x20; // OGF 0x08
	cmd_inputBuffer[i++] = 0x20; // Parameter Total Length = 32
	cmd_inputBuffer[i++] = 0x10; // Scan_Response_Data_Length = 16

								 // AD: Complete Local Name "WP81Battery"
	cmd_inputBuffer[i++] = 0x0C; // Length (1 type byte + 11 name chars)
	cmd_inputBuffer[i++] = 0x09; // Type: Complete Local Name
	cmd_inputBuffer[i++] = 'W';
	cmd_inputBuffer[i++] = 'P';
	cmd_inputBuffer[i++] = '8';
	cmd_inputBuffer[i++] = '1';
	cmd_inputBuffer[i++] = 'B';
	cmd_inputBuffer[i++] = 'a';
	cmd_inputBuffer[i++] = 't';
	cmd_inputBuffer[i++] = 't';
	cmd_inputBuffer[i++] = 'e';
	cmd_inputBuffer[i++] = 'r';
	cmd_inputBuffer[i++] = 'y';

	// AD: TX Power Level (optional, helps ranging)
	cmd_inputBuffer[i++] = 0x02;
	cmd_inputBuffer[i++] = 0x0A; // Type: TX Power Level
	cmd_inputBuffer[i++] = 0x00; // 0 dBm

	// Zero-pad
	while (i < 8 + 32) cmd_inputBuffer[i++] = 0x00;

	printBuffer2HexString(cmd_inputBuffer, i, FALSE, 'c');
	ResetEvent(hEventCmdFinished);
	success = DeviceIoControl(hciControlDeviceCmd, IOCTL_CONTROL_WRITE_HCI, cmd_inputBuffer, i, cmd_outputBuffer, 4, &returned, NULL);
	if (!success) {
		printf("Failed to send Scan Response Data! 0x%08X\n", GetLastError());
		goto exit;
	}
	printf("Scan Response Data sent.\n");
	printf("Waiting for the end of the Scan Response Data command...\n");
	WaitForSingleObject(hEventCmdFinished, 1000);

	printf("Sending LE Set Advertise Enable Command...\n");
	i = 0;
	cmd_inputBuffer[i++] = 0x04; // Length of the IOCTL message
	cmd_inputBuffer[i++] = 0x00;
	cmd_inputBuffer[i++] = 0x00;
	cmd_inputBuffer[i++] = 0x00;
	cmd_inputBuffer[i++] = 0x01; // Command
	cmd_inputBuffer[i++] = 0x0A; // OGF 0x08, OCF 0x000A
	cmd_inputBuffer[i++] = 0x20; // 
	cmd_inputBuffer[i++] = 0x01; // Parameter Total Length
	cmd_inputBuffer[i++] = 0x01; // Advertising_Enable
	printBuffer2HexString(cmd_inputBuffer, i, FALSE, 'c');
	ResetEvent(hEventCmdFinished);
	success = DeviceIoControl(hciControlDeviceCmd, IOCTL_CONTROL_WRITE_HCI, cmd_inputBuffer, i, cmd_outputBuffer, 4, &returned, NULL);
	if (!success)
	{
		printf("Failed to send DeviceIoControl! 0x%08X\n", GetLastError());
		goto exit;
	}
	else
	{
		printf("Set Advertise Enable sent.\n");
		printBuffer2HexString(cmd_outputBuffer, returned, TRUE, 'c');
	}

	printf("Waiting for the end of the Set Advertise Enable command...\n");
	WaitForSingleObject(hEventCmdFinished, 1000);


	printf("Main loop...\n");
	lastUpdate = 0;
	while (mainLoop_continue)
	{
		Sleep(1000);
		lastUpdate++;
		if (lastUpdate >= 60) // refresh every 60 seconds
		{
			lastUpdate = 0;
			// Re-send Set Advertising Data with updated pct
			if (!setAdvertisingData(hciControlDeviceCmd, cmd_inputBuffer, cmd_outputBuffer))
			{
				goto exit;
			}
		}
	}

	result = EXIT_SUCCESS;
exit:
	printf("Send LE Set Advertise Disable Command\n");
	i = 0;
	cmd_inputBuffer[i++] = 0x04; // Length of the IOCTL message
	cmd_inputBuffer[i++] = 0x00;
	cmd_inputBuffer[i++] = 0x00;
	cmd_inputBuffer[i++] = 0x00;
	cmd_inputBuffer[i++] = 0x01; // Command
	cmd_inputBuffer[i++] = 0x0A; // OGF 0x08, OCF 0x000A
	cmd_inputBuffer[i++] = 0x20; // 
	cmd_inputBuffer[i++] = 0x01; // Parameter Total Length
	cmd_inputBuffer[i++] = 0x00; // Advertising_Disable
	printBuffer2HexString(cmd_inputBuffer, i, FALSE, 'c');
	success = DeviceIoControl(hciControlDeviceCmd, IOCTL_CONTROL_WRITE_HCI, cmd_inputBuffer, i, cmd_outputBuffer, 4, &returned, NULL);
	if (!success)
	{
		printf("Failed to send DeviceIoControl! 0x%08X", GetLastError());
	}
	else
	{
		printf("Set Advertise Disable sent\n");
		printBuffer2HexString(cmd_outputBuffer, returned, TRUE, 'c');
		ResetEvent(hEventCmdFinished);
	}

	printf("Wait for the end of the Set Advertise Disable command\n");
	WaitForSingleObject(hEventCmdFinished, 1000);

	readLoop_continue = FALSE;
	ExecuteWithCreateProcess("wp81powertool.exe -b off");

	// Wait for the end of the "read events" and "read ACL data" threads.
	WaitForSingleObject(hThreadEvent, INFINITE);
	CloseHandle(hThreadEvent);
	CloseHandle(hEventCmdFinished);

	CloseHandle(hciControlDeviceCmd);
	free(cmd_inputBuffer);
	free(cmd_outputBuffer);

	return result;
}


