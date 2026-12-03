#include "at_command.h"
#include "cmsis_os2.h"
#include "stdio.h"
#include "string.h"
#include "user_assert.h"
#include "ring_buffer.h"
#include "drv_uart.h"
#include "drv_power_switch.h"

#define AT_COMMAND_RING_SIZE     (AT_COMMAND_MAX_LENGTH * 4)

static uint8_t g_atCommandRingRawBuffer[AT_COMMAND_RING_SIZE];
static RingBuffer_t g_atCommandRingBuffer;
static osMutexId_t g_atCommandMutex;
static bool g_wifiRadioOff = true;
static bool g_wifiRadioSuspended;
static bool g_wifiRadioWasOn;
static void WriteAtCommand(const char *cmd);

/* The caller holds the AT mutex. Consume the complete response before issuing
 * the next query. A missing or unfamiliar reply leaves the radio powered. */
static bool QueryAtReply(const char *command, const char *expected)
{
    char line[AT_COMMAND_MAX_LENGTH];
    bool matched = expected == NULL;
    ClearReceivedAtCommand();
    WriteAtCommand(command);
    uint32_t start = osKernelGetTickCount();
    uint32_t elapsed = 0;
    while (elapsed < 500) {
        bool received = GetReceivedAtCommand(line, 500 - elapsed);
        if (!received) {
            break;
        }
        TrimLineEnd(line);
        int terminal = strcmp(line, "OK");
        int error = strncmp(line, "ERROR", 5);
        if (terminal == 0) {
            return matched;
        }
        if (error == 0) {
            break;
        }
        if (expected != NULL) {
            int result = strcmp(line, expected);
            matched |= result == 0;
        }
        elapsed = osKernelGetTickCount() - start;
    }
    return false;
}

bool WifiRadioIsOff(void)
{
    return g_wifiRadioOff;
}

static void WakeWifiRadio(void)
{
    if (!g_wifiRadioOff) {
        return;
    }
    PowerSwitchSetSource(POWER_SOURCE_WIFI, true);
    osDelay(5);
    Uart2Init();
    Uart2Start();
    osDelay(2000);
    QueryAtReply("ATE0", NULL);
    g_wifiRadioOff = false;
}

static void PowerOffWifiRadio(void)
{
    if (g_wifiRadioOff) {
        return;
    }
    Uart2Suspend();
    PowerSwitchSetSource(POWER_SOURCE_WIFI, false);
    ClearReceivedAtCommand();
    g_wifiRadioOff = true;
}

void WifiRadioSuspend(void)
{
    if (g_wifiRadioSuspended) {
        return;
    }
    g_wifiRadioWasOn = !g_wifiRadioOff;
    g_wifiRadioSuspended = true;
    PowerOffWifiRadio();
}

void WifiRadioResume(void)
{
    if (!g_wifiRadioSuspended) {
        return;
    }
    g_wifiRadioSuspended = false;
    if (g_wifiRadioWasOn) {
        WakeWifiRadio();
    }
}

void WifiRadioStart(void)
{
    WakeWifiRadio();
    ParkIdleWifiRadio();
}

void ParkIdleWifiRadio(void)
{
    if (g_wifiRadioOff) {
        return;
    }
    bool stationOnly = QueryAtReply("AT+WMODE?", "+WMODE:1");
    if (!stationOnly) {
        return;
    }
    bool manualConnect = QueryAtReply("AT+WAUTOCONN?", "+WAUTOCONN:0");
    if (!manualConnect) {
        return;
    }
    bool bluetoothOff = QueryAtReply("AT+BLEMODE?", "+BLEMODE:9");
    if (!bluetoothOff) {
        return;
    }
    bool idle = QueryAtReply("AT+STAINFO?", "+STAINFO:0");
    if (idle) {
        PowerOffWifiRadio();
    }
}

void AtCommandInit(void)
{
    RingBufferInit(&g_atCommandRingBuffer, g_atCommandRingRawBuffer, sizeof(g_atCommandRingRawBuffer));
    g_atCommandMutex = osMutexNew(NULL);
    ASSERT(g_atCommandMutex != NULL);
}

void AtCommandByteReceived(uint8_t byte)
{
    __disable_irq();
    RingBufferWrite(&g_atCommandRingBuffer, &byte, 1);
    __enable_irq();
}

void AtCommandLock(void)
{
    osStatus_t status;

    ASSERT(g_atCommandMutex != NULL);
    status = osMutexAcquire(g_atCommandMutex, osWaitForever);
    ASSERT(status == osOK);
}

void AtCommandUnlock(void)
{
    osStatus_t status;

    ASSERT(g_atCommandMutex != NULL);
    status = osMutexRelease(g_atCommandMutex);
    ASSERT(status == osOK);
}

void ClearReceivedAtCommand(void)
{
    __disable_irq();
    RingBufferClear(&g_atCommandRingBuffer);
    __enable_irq();
}

bool HasReceivedAtCommandData(void)
{
    bool hasData;

    __disable_irq();
    hasData = (RingBufferGetUsedSize(&g_atCommandRingBuffer) > 0);
    __enable_irq();

    return hasData;
}

bool GetReceivedAtCommand(char *buffer, uint32_t timeout)
{
    ASSERT(buffer != NULL);
    if (g_wifiRadioSuspended) {
        buffer[0] = '\0';
        return false;
    }

    uint32_t tick = 0;
    uint32_t index = 0;
    bool overflow = false;

    while (1) {
        uint8_t byte = 0;
        bool hasData = false;

        __disable_irq();
        if (RingBufferGetUsedSize(&g_atCommandRingBuffer) > 0) {
            RingBufferRead(&g_atCommandRingBuffer, &byte, 1);
            hasData = true;
        }
        __enable_irq();

        if (hasData) {
            if (!overflow && index < (AT_COMMAND_MAX_LENGTH - 1)) {
                buffer[index] = (char)byte;
                index++;
            } else {
                overflow = true;
            }

            if (byte == '\n') {
                if (index >= (AT_COMMAND_MAX_LENGTH - 1)) {
                    index = AT_COMMAND_MAX_LENGTH - 1;
                }
                buffer[index] = '\0';
                return true;
            }

            continue;
        }

        if (tick >= timeout) {
            break;
        }

        osDelay(1);
        tick++;
    }

    buffer[0] = '\0';
    return false;
}

void ProcessAtCommand(void)
{
    char received[AT_COMMAND_MAX_LENGTH];
    if (GetReceivedAtCommand(received, 0)) {
        printf("Received AT command: %s", received);
    }
}

void SendAtCommand(const char *cmd)
{
    if (g_wifiRadioSuspended) {
        return;
    }
    WakeWifiRadio();
    WriteAtCommand(cmd);
}

static void WriteAtCommand(const char *cmd)
{
    ASSERT(cmd != NULL);
    uint32_t len = strlen(cmd);
    HAL_UART_Transmit(&huart2, (uint8_t *)cmd, len, 1000);
    uint8_t newline[] = {'\r', '\n'};
    HAL_UART_Transmit(&huart2, newline, sizeof(newline), 1000);
}

void TrimLineEnd(char *str)
{
    ASSERT(str != NULL);

    size_t len = strlen(str);
    while (len > 0 && (str[len - 1] == '\r' || str[len - 1] == '\n')) {
        str[len - 1] = '\0';
        len--;
    }
}

bool SendAtCommandWait(const char *command,
                       const char *expectResult,
                       const char *errResult,
                       uint32_t timeout)
{
    ASSERT(command != NULL);
    ASSERT(expectResult != NULL);

    uint32_t elapsed = 0;
    char received[AT_COMMAND_MAX_LENGTH];

    ClearReceivedAtCommand();
    SendAtCommand(command);
    printf("Sent AT command: %s\n", command);

    while (elapsed < timeout) {
        if (!GetReceivedAtCommand(received, 200)) {
            elapsed += 200;
            continue;
        }
        printf("received:%s", received);

        char trimmed[AT_COMMAND_MAX_LENGTH];
        strncpy(trimmed, received, sizeof(trimmed) - 1);
        trimmed[sizeof(trimmed) - 1] = '\0';
        TrimLineEnd(trimmed);

        if (trimmed[0] == '\0') {
            continue;
        }

        if (strcmp(trimmed, expectResult) == 0) {
            return true;
        }

        if (errResult != NULL && strcmp(trimmed, errResult) == 0) {
            return false;
        }
    }

    return false;
}

