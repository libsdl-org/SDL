/*
  Simple DirectMedia Layer
  Copyright (C) 1997-2026 Sam Lantinga <slouken@libsdl.org>

  This software is provided 'as-is', without any express or implied
  warranty.  In no event will the authors be held liable for any damages
  arising from the use of this software.

  Permission is granted to anyone to use this software for any purpose,
  including commercial applications, and to alter it and redistribute it
  freely, subject to the following restrictions:

  1. The origin of this software must not be misrepresented; you must not
     claim that you wrote the original software. If you use this software
     in a product, an acknowledgment in the product documentation would be
     appreciated but is not required.
  2. Altered source versions must be plainly marked as such, and must not be
     misrepresented as being the original software.
  3. This notice may not be removed or altered from any source distribution.
*/
#include "SDL_internal.h"
#include <stdint.h>

#ifdef SDL_JOYSTICK_HIDAPI

#include "../SDL_sysjoystick.h"
#include "SDL_hidapijoystick_c.h"
#include "SDL_hidapi_rumble.h"
#include "SDL_hidapi_flydigi.h"

#ifdef SDL_JOYSTICK_HIDAPI_FLYDIGI

// Define this if you want to log all packets from the controller
#if 0
#define DEBUG_FLYDIGI_PROTOCOL
#endif

#ifndef DEG2RAD
#define DEG2RAD(x) ((float)(x) * (float)(SDL_PI_F / 180.f))
#endif

enum
{
    SDL_GAMEPAD_BUTTON_FLYDIGI_M1 = 11,
    SDL_GAMEPAD_BUTTON_FLYDIGI_M2,
    SDL_GAMEPAD_BUTTON_FLYDIGI_M3,
    SDL_GAMEPAD_BUTTON_FLYDIGI_M4,
    SDL_GAMEPAD_NUM_BASE_FLYDIGI_BUTTONS
};

enum
{
    SDL_GAMEPAD_NUM_SINGLE_PADDLE_BUTTONS = SDL_GAMEPAD_BUTTON_FLYDIGI_M2 + 1
};

// The maximum number of reports read in a single update
#define FLYDIGI_MAX_REPORTS_PER_UPDATE  64

#define FLYDIGI_ACQUIRE_CONTROLLER_HEARTBEAT_TIME  1000 * 30

// Input reports stall while the controller processes a rumble change, so limit how often we send them
#define FLYDIGI_RUMBLE_INTERVAL_MS      50

// Initialization requests that haven't been answered are resent quickly at first,
// since some controllers take a short time to become ready. Some wireless controllers
// ignore requests when there's been activity recently, so if they don't reply then
// back off to the longer interval.
#define FLYDIGI_INIT_FAST_RETRY_MS      100
#define FLYDIGI_INIT_FAST_PERIOD_MS     1000
#define FLYDIGI_INIT_RETRY_MS           1500

// The initialization timeout, long enough for a couple of slow retries
#define FLYDIGI_INIT_TIMEOUT_MS         4500

#define FLYDIGI_V1_CMD_REPORT_ID        0x05
#define FLYDIGI_V1_HAPTIC_COMMAND       0x0F
#define FLYDIGI_V1_GET_INFO_COMMAND     0xEC

#define FLYDIGI_V2_CMD_REPORT_ID        0x03
#define FLYDIGI_V2_MAGIC1               0x5A
#define FLYDIGI_V2_MAGIC2               0xA5
#define FLYDIGI_V2_GET_INFO_COMMAND     0x01
#define FLYDIGI_V2_CHECK_ARCHITECTURE_COMMAND 0x07
#define FLYDIGI_V2_GET_STATUS_COMMAND   0x10
#define FLYDIGI_V2_SET_STATUS_COMMAND   0x11
#define FLYDIGI_V2_HAPTIC_COMMAND       0x12
#define FLYDIGI_V2_ACQUIRE_CONTROLLER_COMMAND 0x1C
#define FLYDIGI_V2_INPUT_REPORT         0xEF

typedef struct
{
    Uint8 low_frequency;
    Uint8 high_frequency;
    Uint8 left_trigger;
    Uint8 right_trigger;
} SDL_DriverFlydigi_Rumble;

typedef enum
{
    FLYDIGI_STATE_IDENTIFYING,      // Waiting for the architecture and info replies
    FLYDIGI_STATE_CHECKING_STATUS,  // Waiting for the status reply
    FLYDIGI_STATE_READY,
    FLYDIGI_STATE_UNSUPPORTED
} SDL_DriverFlydigi_State;

typedef struct
{
    SDL_HIDAPI_Device *device;
    SDL_DriverFlydigi_State state;
    Uint64 next_init_request;
    Uint64 init_start;
    Uint64 init_timeout;
    Uint8 deviceID;
    bool has_single_paddles;
    bool has_cz;
    bool has_lmrm;
    bool has_circle;
    bool has_trigger_rumble;
    bool wireless;
    bool sensors_supported;
    bool sensors_enabled;
    bool enable_checksum;
    bool architecture_known;
    bool new_architecture;
    Uint16 firmware_version;
    Uint64 sensor_timestamp_ns; // Simulate onboard clock, the input reports in each update are spread evenly since the last update
    Uint64 sensor_timestamp_step_ns;
    Uint64 last_update_ns;
    // Convertion from raw values to meters per second squared.
    float accelScale;
    // Convertion from raw values to radians per second.
    // A negative value means that the gyro axis is inverted.
    // X Y Z
    // https://wiki.libsdl.org/SDL2/SDL_SensorType
    float gyroScale[3];
    Uint64 next_heartbeat;
    Uint64 last_input;
    Uint64 next_reacquire;
    SDL_DriverFlydigi_Rumble rumble;
    SDL_DriverFlydigi_Rumble pending_rumble;
    bool rumble_pending;
    Uint64 next_rumble;
    Uint8 last_state[USB_PACKET_LENGTH];
    Uint8 reports[FLYDIGI_MAX_REPORTS_PER_UPDATE][USB_PACKET_LENGTH];
    int report_sizes[FLYDIGI_MAX_REPORTS_PER_UPDATE];
} SDL_DriverFlydigi_Context;


static void HIDAPI_DriverFlydigi_RegisterHints(SDL_HintCallback callback, void *userdata)
{
    SDL_AddHintCallback(SDL_HINT_JOYSTICK_HIDAPI_FLYDIGI, callback, userdata);
}

static void HIDAPI_DriverFlydigi_UnregisterHints(SDL_HintCallback callback, void *userdata)
{
    SDL_RemoveHintCallback(SDL_HINT_JOYSTICK_HIDAPI_FLYDIGI, callback, userdata);
}

static bool HIDAPI_DriverFlydigi_IsEnabled(void)
{
    return SDL_GetHintBoolean(SDL_HINT_JOYSTICK_HIDAPI_FLYDIGI, SDL_GetHintBoolean(SDL_HINT_JOYSTICK_HIDAPI, SDL_HIDAPI_DEFAULT));
}

static bool HIDAPI_DriverFlydigi_IsSupportedDevice(SDL_HIDAPI_Device *device, const char *name, SDL_GamepadType type, Uint16 vendor_id, Uint16 product_id, Uint16 version, int interface_number, int interface_class, int interface_subclass, int interface_protocol)
{
    if (SDL_IsJoystickFlydigiController(vendor_id, product_id)) {
        if (vendor_id == USB_VENDOR_FLYDIGI_V1) {
            if (interface_number == 2) {
                // Early controllers have their custom protocol on interface 2
                return true;
            }
        } else {
            // Newer controllers have their custom protocol on interface 1 or 2, but
            // only expose one HID interface, so we'll accept any interface we see.
            return true;
        }
    }
    return false;
}

static Uint8 GetControllerType(SDL_HIDAPI_Device *device)
{
    SDL_DriverFlydigi_Context *ctx = (SDL_DriverFlydigi_Context *)device->context;

    Uint8 controller_type = SDL_FLYDIGI_UNKNOWN;
    switch (ctx->deviceID) {
    case 19:
        controller_type = SDL_FLYDIGI_APEX2;
        break;
    case 24:
    case 26:
    case 29:
        controller_type = SDL_FLYDIGI_APEX3;
        break;
    case 84:
        controller_type = SDL_FLYDIGI_APEX4;
        break;
    case 20:
    case 21:
    case 23:
        controller_type = SDL_FLYDIGI_VADER2;
        break;
    case 22:
        controller_type = SDL_FLYDIGI_VADER2_PRO;
        break;
    case 28:
        controller_type = SDL_FLYDIGI_VADER3;
        break;
    case 80:
    case 81:
        controller_type = SDL_FLYDIGI_VADER3_PRO;
        break;
    case 85:
    case 91:
    case 105:
        controller_type = SDL_FLYDIGI_VADER4_PRO;
        break;
    case 95:
        controller_type = SDL_FLYDIGI_DIREWOLF_3;
        break;
    case 128:
    case 129:
        controller_type = SDL_FLYDIGI_APEX5;
        break;
    case 130:
        controller_type = SDL_FLYDIGI_VADER5_PRO;
        break;
    case 132:
        controller_type = SDL_FLYDIGI_DIREWOLF_4;
        break;
    case 133:
    case 134:
        controller_type = SDL_FLYDIGI_APEX5;
        break;
    case 149: //Apex6
    case 150: //Apex6 Pro
    case 152: //Apex 6 Pro Phantom Blade Zero
        controller_type = SDL_FLYDIGI_APEX6;
        break;
    default:
        // Try to guess from the name of the controller
        if (SDL_strcasestr(device->name, "VADER") != NULL) {
            if (SDL_strstr(device->name, "VADER2") != NULL) {
                controller_type = SDL_FLYDIGI_VADER2;
            } else if (SDL_strstr(device->name, "VADER3") != NULL) {
                controller_type = SDL_FLYDIGI_VADER3;
            } else if (SDL_strstr(device->name, "VADER4") != NULL) {
                controller_type = SDL_FLYDIGI_VADER4_PRO;
            } else if (SDL_strstr(device->name, "Vader 5") != NULL) {
                controller_type = SDL_FLYDIGI_VADER5_PRO;
            }
        } else if (SDL_strstr(device->name, "APEX") != NULL) {
            if (SDL_strstr(device->name, "APEX2") != NULL) {
                controller_type = SDL_FLYDIGI_APEX2;
            } else if (SDL_strstr(device->name, "APEX3") != NULL) {
                controller_type = SDL_FLYDIGI_APEX3;
            } else if (SDL_strstr(device->name, "APEX4") != NULL) {
                controller_type = SDL_FLYDIGI_APEX4;
            } else if (SDL_strstr(device->name, "APEX5") != NULL) {
                controller_type = SDL_FLYDIGI_APEX5;
            } else if (SDL_strstr(device->name, "APEX 6") != NULL) {
                controller_type = SDL_FLYDIGI_APEX6;
            }
        }
        break;
    }
    return controller_type;
}

static void HIDAPI_DriverFlydigi_UpdateDeviceIdentity(SDL_HIDAPI_Device *device)
{
    SDL_DriverFlydigi_Context *ctx = (SDL_DriverFlydigi_Context *)device->context;

    Uint8 controller_type = GetControllerType(device);

    device->guid.data[15] = controller_type;

    switch (controller_type) {
    case SDL_FLYDIGI_APEX2:
        HIDAPI_SetDeviceName(device, "Flydigi Apex 2");
        break;
    case SDL_FLYDIGI_APEX3:
        HIDAPI_SetDeviceName(device, "Flydigi Apex 3");
        // The sensor data is only sent over a wired connection
        if (!ctx->wireless) {
            ctx->sensors_supported = true;
        }
        ctx->accelScale = SDL_STANDARD_GRAVITY / 4096.0f;
        ctx->gyroScale[0] = -DEG2RAD(12750.0f);
        ctx->gyroScale[1] = -DEG2RAD(12750.0f);
        ctx->gyroScale[2] = DEG2RAD(3500.0f);
        break;
    case SDL_FLYDIGI_APEX4:
        HIDAPI_SetDeviceName(device, "Flydigi Apex 4");
        // The sensor data is only sent while the controller is in mouse mode,
        // so don't enable sensors.
        break;
    case SDL_FLYDIGI_APEX5:
        HIDAPI_SetDeviceName(device, "Flydigi Apex 5");
        ctx->has_lmrm = true;
        ctx->sensors_supported = true;
        ctx->accelScale = SDL_STANDARD_GRAVITY / 4096.0f;
        ctx->gyroScale[0] = DEG2RAD(2000.0f); // Scale is the same for all axis.
        break;
    case SDL_FLYDIGI_APEX6:
        HIDAPI_SetDeviceName(device, "Flydigi Apex 6");
        ctx->enable_checksum = true;
        ctx->has_lmrm = true;
        ctx->sensors_supported = true;
        ctx->accelScale = SDL_STANDARD_GRAVITY / 4096.0f;
        ctx->gyroScale[0] = DEG2RAD(2000.0f); // Scale is the same for all axis.
        break;
    case SDL_FLYDIGI_VADER2:
        HIDAPI_SetDeviceName(device, "Flydigi Vader 2");
        ctx->has_cz = true;
        break;
    case SDL_FLYDIGI_VADER2_PRO:
        HIDAPI_SetDeviceName(device, "Flydigi Vader 2 Pro");
        ctx->has_cz = true;
        // The sensor data is only sent over a wired connection
        if (!ctx->wireless) {
            ctx->sensors_supported = true;
        }
        ctx->accelScale = SDL_STANDARD_GRAVITY / 4096.0f;
        ctx->gyroScale[0] = -DEG2RAD(12750.0f);
        ctx->gyroScale[1] = -DEG2RAD(12750.0f);
        ctx->gyroScale[2] = DEG2RAD(3500.0f);
        break;
    case SDL_FLYDIGI_VADER3:
        HIDAPI_SetDeviceName(device, "Flydigi Vader 3");
        ctx->has_cz = true;
        break;
    case SDL_FLYDIGI_VADER3_PRO:
        HIDAPI_SetDeviceName(device, "Flydigi Vader 3 Pro");
        ctx->has_cz = true;
        ctx->sensors_supported = true;
        ctx->accelScale = SDL_STANDARD_GRAVITY / 256.0f;
        ctx->gyroScale[0] = -DEG2RAD(72000.0f);
        ctx->gyroScale[1] = -DEG2RAD(72000.0f);
        ctx->gyroScale[2] = -DEG2RAD(1200.0f);
        break;
    case SDL_FLYDIGI_VADER4_PRO:
        HIDAPI_SetDeviceName(device, "Flydigi Vader 4 Pro");
        ctx->has_cz = true;
        ctx->has_trigger_rumble = true;
        ctx->sensors_supported = true;
        ctx->accelScale = SDL_STANDARD_GRAVITY / 256.0f;
        ctx->gyroScale[0] = -DEG2RAD(72000.0f);
        ctx->gyroScale[1] = -DEG2RAD(72000.0f);
        ctx->gyroScale[2] = -DEG2RAD(1200.0f);
        break;
    case SDL_FLYDIGI_VADER5_PRO:
        HIDAPI_SetDeviceName(device, "Flydigi Vader 5 Pro");
        // The Vader 5 Pro doesn't send the checksum over the dongle with firmware 7.1.5.4
        if (ctx->firmware_version >= 0x7228) {
            ctx->enable_checksum = true;
        }
        ctx->has_cz = true;
        ctx->has_lmrm = true;
        ctx->has_circle = true;
        ctx->has_trigger_rumble = true;
        ctx->sensors_supported = true;
        ctx->accelScale = SDL_STANDARD_GRAVITY / 4096.0f;
        ctx->gyroScale[0] = DEG2RAD(2000.0f); // Scale is the same for all axis.
        break;
    case SDL_FLYDIGI_DIREWOLF_3:
        HIDAPI_SetDeviceName(device, "Flydigi Direwolf 3");
        ctx->has_single_paddles = true;
        ctx->sensors_supported = true;
        ctx->accelScale = SDL_STANDARD_GRAVITY / 256.0f;
        ctx->gyroScale[0] = -DEG2RAD(132000.0f);
        ctx->gyroScale[1] = -DEG2RAD(130000.0f);
        ctx->gyroScale[2] = -DEG2RAD(2000.0f);
        break;
    case SDL_FLYDIGI_DIREWOLF_4:
        HIDAPI_SetDeviceName(device, "Flydigi Direwolf 4");
        ctx->has_single_paddles = true;
        ctx->sensors_supported = true;
        ctx->accelScale = SDL_STANDARD_GRAVITY / 256.0f;
        ctx->gyroScale[0] = -DEG2RAD(132000.0f);
        ctx->gyroScale[1] = -DEG2RAD(130000.0f);
        ctx->gyroScale[2] = -DEG2RAD(2000.0f);
        break;
    default:
        SDL_LogDebug(SDL_LOG_CATEGORY_INPUT, "Unknown FlyDigi controller with ID %d, name '%s'", ctx->deviceID, device->name);
        break;
    }
}

static void HIDAPI_DriverFlydigi_SetAvailable(SDL_HIDAPI_Device *device, bool available)
{
    if (available) {
        // Include this device in queries so the Xbox endpoint is hidden
        device->unavailable = false;

        if (device->num_joysticks == 0) {
            HIDAPI_JoystickConnected(device, NULL);
        }
    } else if (!device->unavailable) {
        // Don't include this device in queries so the Xbox endpoint shows up
        device->unavailable = true;

        if (device->num_joysticks > 0) {
            HIDAPI_JoystickDisconnected(device, device->joysticks[0]);
        } else {
            SDL_RequestJoystickDeviceUpdate(true);
        }
    }
}

static bool HIDAPI_DriverFlydigi_UsesUnnumberedReports(SDL_HIDAPI_Device *device)
{
    // We know that at the very least the Vader 5 now uses unnumbered reports for commands instead of FLYDIGI_V2_CMD_REPORT_ID.
    // If other Flydigi things prove to do the same, we can tweak this check to be more general.
    return (device->vendor_id == USB_VENDOR_FLYDIGI_V2 && (device->product_id == USB_PRODUCT_FLYDIGI_V2_VADER || device->product_id == USB_PRODUCT_FLYDIGI_V2_APEX6));
}

static int HIDAPI_DriverFlydigi_WritePacket(SDL_HIDAPI_Device *device, const Uint8 *data, size_t size)
{
    if (HIDAPI_DriverFlydigi_UsesUnnumberedReports(device) && data[0] == FLYDIGI_V2_CMD_REPORT_ID) {
        // Zero out the report byte.
        Uint8 output[USB_PACKET_LENGTH];
        SDL_memcpy(output, data, SDL_min(size, USB_PACKET_LENGTH));
        output[0] = 0;
        return SDL_hid_write(device->dev, output, SDL_min(size, USB_PACKET_LENGTH));
    }

    return SDL_hid_write(device->dev, data, size);
}


static Uint64 HIDAPI_DriverFlydigi_GetNextInitRequest(SDL_DriverFlydigi_Context *ctx, Uint64 now)
{
    if (now < ctx->init_start + FLYDIGI_INIT_FAST_PERIOD_MS) {
        return now + FLYDIGI_INIT_FAST_RETRY_MS;
    } else {
        return now + FLYDIGI_INIT_RETRY_MS;
    }
}

static bool HIDAPI_DriverFlydigi_SendInfoRequestV1(SDL_HIDAPI_Device *device)
{
    const Uint8 cmd[] = {
        FLYDIGI_V1_CMD_REPORT_ID,
        FLYDIGI_V1_GET_INFO_COMMAND,
        0, 0, 0, 0, 0, 0, 0, 0, 0, 0
    };

    if (HIDAPI_DriverFlydigi_WritePacket(device, cmd, sizeof(cmd)) < 0) {
        return SDL_SetError("Couldn't query controller info");
    }
    return true;
}

static bool HIDAPI_DriverFlydigi_IsInfoResponseV1(const Uint8 *data, int size)
{
    if (size != 32) {
        return false;
    }
    if (data[0] == 0x04 && data[1] == 0xFE) {
        // This is an input report
        return false;
    }
    if (data[15] != FLYDIGI_V1_GET_INFO_COMMAND) {
        return false;
    }
    return true;
}

static void HIDAPI_DriverFlydigi_HandleInfoResponseV1(SDL_HIDAPI_Device *device, const Uint8 *data)
{
    SDL_DriverFlydigi_Context *ctx = (SDL_DriverFlydigi_Context *)device->context;

    ctx->deviceID = data[3];
    ctx->firmware_version = LOAD16(data[9], data[10]);

    char serial[9];
    (void)SDL_snprintf(serial, sizeof(serial), "%.2x%.2x%.2x%.2x", data[5], data[6], data[7], data[8]);
    HIDAPI_SetDeviceSerial(device, serial);

    // The Vader 2 with firmware 6.0.4.9 doesn't report the connection state
    // The Direwolf 3 has its own firmware numbering (5.3.1.5) and does report it
    if (ctx->firmware_version > 0x6049 || GetControllerType(device) >= SDL_FLYDIGI_DIREWOLF_3) {
        switch (data[13]) {
        case 0:
            // Wireless connection
            ctx->wireless = true;
            break;
        case 1:
            // Wired connection
            ctx->wireless = false;
            break;
        default:
            break;
        }
    }

    HIDAPI_DriverFlydigi_UpdateDeviceIdentity(device);

    // There's no status check on these controllers, they're ready to go
    ctx->state = FLYDIGI_STATE_READY;
    ctx->init_timeout = 0;
    HIDAPI_DriverFlydigi_SetAvailable(device, true);
}

static bool HIDAPI_DriverFlydigi_SendInfoRequest(SDL_HIDAPI_Device *device)
{
    const Uint8 cmd[] = {
        FLYDIGI_V2_CMD_REPORT_ID,
        FLYDIGI_V2_MAGIC1,
        FLYDIGI_V2_MAGIC2,
        FLYDIGI_V2_GET_INFO_COMMAND,
        2,
        0
    };

    if (HIDAPI_DriverFlydigi_WritePacket(device, cmd, sizeof(cmd)) < 0) {
        return SDL_SetError("Couldn't query controller info");
    }
    return true;
}

static void HIDAPI_DriverFlydigi_HandleInfoResponse(SDL_Joystick *joystick, SDL_DriverFlydigi_Context *ctx, Uint8 *data, int size)
{
    SDL_PowerState state;
    int percent;
    Uint8 status = (data[11] >> 4) & 0x0F;
    Uint8 level = (data[11] & 0x0F);

    switch (status) {
    case 0:
        state = SDL_POWERSTATE_ON_BATTERY;
        if (ctx->device->guid.data[15] == SDL_FLYDIGI_APEX6) {
            percent = level * 10;
        } else {
            percent = level * 20;
        }
        break;
    case 1:
        state = SDL_POWERSTATE_CHARGING;
        if (ctx->device->guid.data[15] == SDL_FLYDIGI_APEX6) {
            percent = level * 10;
        } else {
            percent = level * 20;
        }
        break;
    case 2:
        state = SDL_POWERSTATE_CHARGED;
        percent = 100;
        break;
    default:
        state = SDL_POWERSTATE_UNKNOWN;
        percent = 0;
        break;
    }
    SDL_SendJoystickPowerInfo(joystick, state, percent);
}

static bool HIDAPI_DriverFlydigi_SendCheckArchitectureRequest(SDL_HIDAPI_Device *device)
{
    const Uint8 cmd[] = {
        FLYDIGI_V2_CMD_REPORT_ID,
        FLYDIGI_V2_MAGIC1,
        FLYDIGI_V2_MAGIC2,
        FLYDIGI_V2_CHECK_ARCHITECTURE_COMMAND,
        2,
        0
    };

    if (HIDAPI_DriverFlydigi_WritePacket(device, cmd, sizeof(cmd)) < 0) {
        return SDL_SetError("Couldn't query controller info");
    }
    return true;
}

static void HIDAPI_DriverFlydigi_HandleArchitectureResponse(SDL_HIDAPI_Device *device, const Uint8 *data)
{
    SDL_DriverFlydigi_Context *ctx = (SDL_DriverFlydigi_Context *)device->context;

    ctx->new_architecture = (data[3] == 1 && data[4] == 0);
    ctx->architecture_known = true;

    // Ask for the controller info, and give the controller time to answer before retrying
    HIDAPI_DriverFlydigi_SendInfoRequest(device);
    ctx->next_init_request = HIDAPI_DriverFlydigi_GetNextInitRequest(ctx, SDL_GetTicks());
}

static bool HIDAPI_DriverFlydigi_SendAcquireRequest(SDL_HIDAPI_Device *device, bool acquire)
{
    const Uint8 cmd[32] = {
        FLYDIGI_V2_CMD_REPORT_ID,
        FLYDIGI_V2_MAGIC1,
        FLYDIGI_V2_MAGIC2,
        FLYDIGI_V2_ACQUIRE_CONTROLLER_COMMAND,
        23,
        acquire ? 1 : 0,
        'S', 'D', 'L', 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0
    };

    if (HIDAPI_DriverFlydigi_WritePacket(device, cmd, sizeof(cmd)) < 0) {
        return SDL_SetError("Couldn't send acquire command");
    }
    return true;
}

static void HIDAPI_DriverFlydigi_HandleAcquireResponse(SDL_HIDAPI_Device *device, Uint8 *data, int size)
{
    // This response might be from another application (e.g. the Space Station Service)
    // so let's rely on the status response to determine whether the controller is available
}

static bool HIDAPI_DriverFlydigi_SendStatusRequest(SDL_HIDAPI_Device *device)
{
    const Uint8 cmd[] = {
        FLYDIGI_V2_CMD_REPORT_ID,
        FLYDIGI_V2_MAGIC1,
        FLYDIGI_V2_MAGIC2,
        FLYDIGI_V2_GET_STATUS_COMMAND,
        2,
        0
    };

    if (HIDAPI_DriverFlydigi_WritePacket(device, cmd, sizeof(cmd)) < 0) {
        return SDL_SetError("Couldn't query controller status");
    }
    return true;
}

static void HIDAPI_DriverFlydigi_HandleStatusResponse(SDL_HIDAPI_Device *device, Uint8 *data, int size)
{
    if (data[9] == 1) {
        HIDAPI_DriverFlydigi_SetAvailable(device, true);
    } else {
        // Click "Allow third-party apps to take over mappings" in the FlyDigi Space Station app
        HIDAPI_DriverFlydigi_SetAvailable(device, false);
    }
}

static void HIDAPI_DriverFlydigi_HandleIdentityResponse(SDL_HIDAPI_Device *device, const Uint8 *data)
{
    SDL_DriverFlydigi_Context *ctx = (SDL_DriverFlydigi_Context *)device->context;

    // Check the firmware version
    Uint16 min_firmware_version;
    ctx->firmware_version = LOAD16(data[16], data[15]);
    switch (device->product_id) {
    case USB_PRODUCT_FLYDIGI_V2_APEX:
        // Minimum supported firmware version, Apex 5
        min_firmware_version = 0x7031;
        break;
    case USB_PRODUCT_FLYDIGI_V2_VADER:
        // Minimum supported firmware version, Vader 5 Pro
        min_firmware_version = 0x7141;
        break;
    default:
        // Unknown product, presumably this version is okay?
        min_firmware_version = 0;
        break;
    }
    if (ctx->firmware_version < min_firmware_version) {
        SDL_LogDebug(SDL_LOG_CATEGORY_INPUT, "Unsupported Flydigi firmware version 0x%.4x", ctx->firmware_version);
        ctx->state = FLYDIGI_STATE_UNSUPPORTED;
        ctx->init_timeout = 0;
        HIDAPI_DriverFlydigi_SetAvailable(device, false);
        return;
    }

    if (ctx->new_architecture) {
        switch (data[6]) {
        case 0:
            // Wired connection
            ctx->wireless = false;
            break;
        case 1:
            // Wireless connection
            ctx->wireless = true;
            break;
        default:
            break;
        }
    } else {
        switch (data[6]) {
        case 1:
            // Wired connection
            ctx->wireless = false;
            break;
        case 2:
            // Wireless connection
            ctx->wireless = true;
            break;
        default:
            break;
        }
    }
    ctx->deviceID = data[5];

    HIDAPI_DriverFlydigi_UpdateDeviceIdentity(device);

    // See whether we can acquire the controller
    ctx->state = FLYDIGI_STATE_CHECKING_STATUS;
    HIDAPI_DriverFlydigi_SendStatusRequest(device);
    ctx->next_init_request = HIDAPI_DriverFlydigi_GetNextInitRequest(ctx, SDL_GetTicks());
}

static bool HIDAPI_DriverFlydigi_InitDevice(SDL_HIDAPI_Device *device)
{
    SDL_DriverFlydigi_Context *ctx = (SDL_DriverFlydigi_Context *)SDL_calloc(1, sizeof(*ctx));
    if (!ctx) {
        return false;
    }
    ctx->device = device;
    ctx->last_update_ns = SDL_GetTicksNS();

    device->context = ctx;

    // The controller is identified in UpdateDevice(), and while we're waiting the device
    // stays available so other endpoints are hidden until we know which one to use.
    ctx->state = FLYDIGI_STATE_IDENTIFYING;
    ctx->next_init_request = 0;
    ctx->init_start = SDL_GetTicks();
    ctx->init_timeout = ctx->init_start + FLYDIGI_INIT_TIMEOUT_MS;

    return true;
}

static bool HIDAPI_DriverFlydigi_OpenJoystick(SDL_HIDAPI_Device *device, SDL_Joystick *joystick)
{
    SDL_DriverFlydigi_Context *ctx = (SDL_DriverFlydigi_Context *)device->context;

    SDL_AssertJoysticksLocked();

    SDL_zeroa(ctx->last_state);
    ctx->next_heartbeat = 0;
    ctx->last_input = SDL_GetTicks();
    ctx->next_reacquire = 0;
    SDL_zero(ctx->rumble);
    SDL_zero(ctx->pending_rumble);
    ctx->rumble_pending = false;
    ctx->next_rumble = 0;

    // Initialize the joystick capabilities
    if (ctx->has_single_paddles) {
        joystick->nbuttons = SDL_GAMEPAD_NUM_SINGLE_PADDLE_BUTTONS;
    } else {
        joystick->nbuttons = SDL_GAMEPAD_NUM_BASE_FLYDIGI_BUTTONS;
    }
    if (ctx->has_cz) {
        joystick->nbuttons += 2;
    }
    if (ctx->has_lmrm) {
        joystick->nbuttons += 2;
    }
    if (ctx->has_circle) {
        joystick->nbuttons += 1;
    }
    joystick->naxes = SDL_GAMEPAD_AXIS_COUNT;
    joystick->nhats = 1;

    if (ctx->wireless) {
        joystick->connection_state = SDL_JOYSTICK_CONNECTION_WIRELESS;
    }

    if (ctx->sensors_supported) {
        // The sensor rate varies dynamically, so report it as unknown
        SDL_PrivateJoystickAddSensor(joystick, SDL_SENSOR_GYRO, 0.0f);
        SDL_PrivateJoystickAddSensor(joystick, SDL_SENSOR_ACCEL, 0.0f);
    }
    return true;
}

static bool HIDAPI_DriverFlydigi_SendRumbleV1(SDL_HIDAPI_Device *device, const SDL_DriverFlydigi_Rumble *rumble)
{
    Uint8 rumble_packet[] = { FLYDIGI_V1_CMD_REPORT_ID, FLYDIGI_V1_HAPTIC_COMMAND, 0, 0, 0, 0 };
    rumble_packet[2] = rumble->low_frequency;
    rumble_packet[3] = rumble->high_frequency;
    rumble_packet[4] = rumble->left_trigger;
    rumble_packet[5] = rumble->right_trigger;

    if (SDL_HIDAPI_SendRumble(device, rumble_packet, sizeof(rumble_packet)) != sizeof(rumble_packet)) {
        return SDL_SetError("Couldn't send rumble packet");
    }
    return true;
}

static bool HIDAPI_DriverFlydigi_SendRumbleV2(SDL_HIDAPI_Device *device, const SDL_DriverFlydigi_Rumble *rumble)
{
    Uint8 rumble_packet[] = { FLYDIGI_V2_CMD_REPORT_ID, FLYDIGI_V2_MAGIC1, FLYDIGI_V2_MAGIC2, FLYDIGI_V2_HAPTIC_COMMAND, 6, 0, 0, 0, 0, 0 };
    rumble_packet[5] = rumble->low_frequency;
    rumble_packet[6] = rumble->high_frequency;
    rumble_packet[7] = rumble->left_trigger;
    rumble_packet[8] = rumble->right_trigger;
    if (HIDAPI_DriverFlydigi_UsesUnnumberedReports(device)) {
        rumble_packet[0] = 0;
    }

    if (SDL_HIDAPI_SendRumble(device, rumble_packet, sizeof(rumble_packet)) != sizeof(rumble_packet)) {
        return SDL_SetError("Couldn't send rumble packet");
    }
    return true;
}

static bool HIDAPI_DriverFlydigi_UpdateRumble(SDL_DriverFlydigi_Context *ctx)
{
    const Uint64 now = SDL_GetTicks();

    if (!ctx->rumble_pending || now < ctx->next_rumble) {
        return true;
    }
    ctx->next_rumble = now + FLYDIGI_RUMBLE_INTERVAL_MS;

    SDL_DriverFlydigi_Rumble rumble = ctx->pending_rumble;

    if (SDL_memcmp(&ctx->rumble, &ctx->pending_rumble, sizeof(ctx->rumble)) == 0) {
        ctx->rumble_pending = false;
    } else {
        // Send the current values next
        ctx->pending_rumble = ctx->rumble;
    }

    if (ctx->device->vendor_id == USB_VENDOR_FLYDIGI_V1) {
        return HIDAPI_DriverFlydigi_SendRumbleV1(ctx->device, &rumble);
    } else {
        return HIDAPI_DriverFlydigi_SendRumbleV2(ctx->device, &rumble);
    }
}

static bool HIDAPI_DriverFlydigi_SetRumble(SDL_DriverFlydigi_Context *ctx)
{
    const SDL_DriverFlydigi_Rumble *rumble = &ctx->rumble;

    if (ctx->rumble_pending) {
        // Keep the strongest rumble requested until we can send it
        SDL_DriverFlydigi_Rumble *pending = &ctx->pending_rumble;
        pending->low_frequency = SDL_max(pending->low_frequency, rumble->low_frequency);
        pending->high_frequency = SDL_max(pending->high_frequency, rumble->high_frequency);
        pending->left_trigger = SDL_max(pending->left_trigger, rumble->left_trigger);
        pending->right_trigger = SDL_max(pending->right_trigger, rumble->right_trigger);
    } else {
        ctx->pending_rumble = *rumble;
        ctx->rumble_pending = true;
    }
    return HIDAPI_DriverFlydigi_UpdateRumble(ctx);
}

static bool HIDAPI_DriverFlydigi_RumbleJoystick(SDL_HIDAPI_Device *device, SDL_Joystick *joystick, Uint16 low_frequency_rumble, Uint16 high_frequency_rumble)
{
    SDL_DriverFlydigi_Context *ctx = (SDL_DriverFlydigi_Context *)device->context;

    ctx->rumble.low_frequency = low_frequency_rumble >> 8;
    ctx->rumble.high_frequency = high_frequency_rumble >> 8;

    return HIDAPI_DriverFlydigi_SetRumble(ctx);
}

static bool HIDAPI_DriverFlydigi_RumbleJoystickTriggers(SDL_HIDAPI_Device *device, SDL_Joystick *joystick, Uint16 left_rumble, Uint16 right_rumble)
{
    SDL_DriverFlydigi_Context *ctx = (SDL_DriverFlydigi_Context *)device->context;

    if (!ctx->has_trigger_rumble) {
        return SDL_Unsupported();
    }

    ctx->rumble.left_trigger = left_rumble >> 8;
    ctx->rumble.right_trigger = right_rumble >> 8;

    return HIDAPI_DriverFlydigi_SetRumble(ctx);
}

static Uint32 HIDAPI_DriverFlydigi_GetJoystickCapabilities(SDL_HIDAPI_Device *device, SDL_Joystick *joystick)
{
    SDL_DriverFlydigi_Context *ctx = (SDL_DriverFlydigi_Context *)device->context;
    Uint32 caps = SDL_JOYSTICK_CAP_RUMBLE;

    if (ctx->has_trigger_rumble) {
        caps |= SDL_JOYSTICK_CAP_TRIGGER_RUMBLE;
    }
    return caps;
}

static bool HIDAPI_DriverFlydigi_SetJoystickSensorsEnabled(SDL_HIDAPI_Device *device, SDL_Joystick *joystick, bool enabled)
{
    SDL_DriverFlydigi_Context *ctx = (SDL_DriverFlydigi_Context *)device->context;
    if (ctx->sensors_supported) {
        ctx->sensors_enabled = enabled;
        return true;
    }
    return SDL_Unsupported();
}

static void HIDAPI_DriverFlydigi_HandleStatePacketV1(SDL_Joystick *joystick, SDL_DriverFlydigi_Context *ctx, Uint8 *data, int size)
{
    Sint16 axis;
    Uint64 timestamp = SDL_GetTicksNS();

    Uint8 extra_button_index = SDL_GAMEPAD_NUM_BASE_FLYDIGI_BUTTONS;

    if (ctx->last_state[9] != data[9]) {
        Uint8 hat;

        switch (data[9] & 0x0F) {
        case 0x01u:
            hat = SDL_HAT_UP;
            break;
        case 0x02u | 0x01u:
            hat = SDL_HAT_RIGHTUP;
            break;
        case 0x02u:
            hat = SDL_HAT_RIGHT;
            break;
        case 0x02u | 0x04u:
            hat = SDL_HAT_RIGHTDOWN;
            break;
        case 0x04u:
            hat = SDL_HAT_DOWN;
            break;
        case 0x08u | 0x04u:
            hat = SDL_HAT_LEFTDOWN;
            break;
        case 0x08u:
            hat = SDL_HAT_LEFT;
            break;
        case 0x08u | 0x01u:
            hat = SDL_HAT_LEFTUP;
            break;
        default:
            hat = SDL_HAT_CENTERED;
            break;
        }
        SDL_SendJoystickHat(timestamp, joystick, 0, hat);

        SDL_SendJoystickButton(timestamp, joystick, SDL_GAMEPAD_BUTTON_SOUTH, ((data[9] & 0x10) != 0));
        SDL_SendJoystickButton(timestamp, joystick, SDL_GAMEPAD_BUTTON_EAST, ((data[9] & 0x20) != 0));
        SDL_SendJoystickButton(timestamp, joystick, SDL_GAMEPAD_BUTTON_BACK, ((data[9] & 0x40) != 0));
        SDL_SendJoystickButton(timestamp, joystick, SDL_GAMEPAD_BUTTON_WEST, ((data[9] & 0x80) != 0));
    }

    if (ctx->last_state[10] != data[10]) {
        SDL_SendJoystickButton(timestamp, joystick, SDL_GAMEPAD_BUTTON_NORTH, ((data[10] & 0x01) != 0));
        SDL_SendJoystickButton(timestamp, joystick, SDL_GAMEPAD_BUTTON_START, ((data[10] & 0x02) != 0));
        SDL_SendJoystickButton(timestamp, joystick, SDL_GAMEPAD_BUTTON_LEFT_SHOULDER, ((data[10] & 0x04) != 0));
        SDL_SendJoystickButton(timestamp, joystick, SDL_GAMEPAD_BUTTON_RIGHT_SHOULDER, ((data[10] & 0x08) != 0));
        SDL_SendJoystickButton(timestamp, joystick, SDL_GAMEPAD_BUTTON_LEFT_STICK, ((data[10] & 0x40) != 0));
        SDL_SendJoystickButton(timestamp, joystick, SDL_GAMEPAD_BUTTON_RIGHT_STICK, ((data[10] & 0x80) != 0));
    }

    if (ctx->last_state[7] != data[7]) {
        SDL_SendJoystickButton(timestamp, joystick, SDL_GAMEPAD_BUTTON_FLYDIGI_M1, ((data[7] & 0x04) != 0));
        SDL_SendJoystickButton(timestamp, joystick, SDL_GAMEPAD_BUTTON_FLYDIGI_M2, ((data[7] & 0x08) != 0));
        if (!ctx->has_single_paddles) {
            SDL_SendJoystickButton(timestamp, joystick, SDL_GAMEPAD_BUTTON_FLYDIGI_M3, ((data[7] & 0x10) != 0));
            SDL_SendJoystickButton(timestamp, joystick, SDL_GAMEPAD_BUTTON_FLYDIGI_M4, ((data[7] & 0x20) != 0));
        }
        if (ctx->has_cz) {
            SDL_SendJoystickButton(timestamp, joystick, extra_button_index++, ((data[7] & 0x01) != 0));
            SDL_SendJoystickButton(timestamp, joystick, extra_button_index++, ((data[7] & 0x02) != 0));
        }
    }

    if (ctx->last_state[8] != data[8]) {
        SDL_SendJoystickButton(timestamp, joystick, SDL_GAMEPAD_BUTTON_GUIDE, ((data[8] & 0x08) != 0));
        // The '+' button is used to toggle gyro mouse mode, so don't pass that to the application
        // SDL_SendJoystickButton(timestamp, joystick, extra_button_index++, ((data[8] & 0x01) != 0));
        // The '-' button is only available on the Vader 2, for simplicity let's ignore that
        // SDL_SendJoystickButton(timestamp, joystick, extra_button_index++, ((data[8] & 0x10) != 0));
    }

#define READ_STICK_AXIS(offset) \
    (data[offset] == 0x7f ? 0 : (Sint16)HIDAPI_RemapVal((float)((int)data[offset] - 0x7f), -0x7f, 0xff - 0x7f, SDL_MIN_SINT16, SDL_MAX_SINT16))
    {
        axis = READ_STICK_AXIS(17);
        SDL_SendJoystickAxis(timestamp, joystick, SDL_GAMEPAD_AXIS_LEFTX, axis);
        axis = READ_STICK_AXIS(19);
        SDL_SendJoystickAxis(timestamp, joystick, SDL_GAMEPAD_AXIS_LEFTY, axis);
        axis = READ_STICK_AXIS(21);
        SDL_SendJoystickAxis(timestamp, joystick, SDL_GAMEPAD_AXIS_RIGHTX, axis);
        axis = READ_STICK_AXIS(22);
        SDL_SendJoystickAxis(timestamp, joystick, SDL_GAMEPAD_AXIS_RIGHTY, axis);
    }
#undef READ_STICK_AXIS

#define READ_TRIGGER_AXIS(offset) \
    (Sint16)(((int)data[offset] * 257) - 32768)
    {
        axis = READ_TRIGGER_AXIS(23);
        SDL_SendJoystickAxis(timestamp, joystick, SDL_GAMEPAD_AXIS_LEFT_TRIGGER, axis);
        axis = READ_TRIGGER_AXIS(24);
        SDL_SendJoystickAxis(timestamp, joystick, SDL_GAMEPAD_AXIS_RIGHT_TRIGGER, axis);
    }
#undef READ_TRIGGER_AXIS

    if (ctx->sensors_enabled) {
        Uint64 sensor_timestamp;
        float values[3];

        // Advance the imu sensor time stamp by the report interval for this update
        sensor_timestamp = ctx->sensor_timestamp_ns;
        ctx->sensor_timestamp_ns += ctx->sensor_timestamp_step_ns;

        const float *flGyroScale = ctx->gyroScale;
        values[0] = LOAD16(data[26], data[27]) * flGyroScale[0] / INT16_MAX; // Acceleration along pitch axis
        values[1] = LOAD16(data[18], data[20]) * flGyroScale[1] / INT16_MAX;  // Acceleration along yaw axis
        values[2] = LOAD16(data[29], data[30]) * flGyroScale[2] / INT16_MAX;  // Acceleration along roll axis
        SDL_SendJoystickSensor(timestamp, joystick, SDL_SENSOR_GYRO, sensor_timestamp, values, 3);

        const float flAccelScale = ctx->accelScale;
        values[0] = -LOAD16(data[11], data[12]) * flAccelScale; // Acceleration along pitch axis
        values[1] = LOAD16(data[15], data[16]) * flAccelScale;  // Acceleration along yaw axis
        values[2] = LOAD16(data[13], data[14]) * flAccelScale;  // Acceleration along roll axis
        SDL_SendJoystickSensor(timestamp, joystick, SDL_SENSOR_ACCEL, sensor_timestamp, values, 3);
    }

    SDL_memcpy(ctx->last_state, data, SDL_min(size, sizeof(ctx->last_state)));
}

static void HIDAPI_DriverFlydigi_HandlePacketV1(SDL_Joystick *joystick, SDL_DriverFlydigi_Context *ctx, Uint8 *data, int size)
{
    if (ctx->state == FLYDIGI_STATE_IDENTIFYING &&
        HIDAPI_DriverFlydigi_IsInfoResponseV1(data, size)) {
        HIDAPI_DriverFlydigi_HandleInfoResponseV1(ctx->device, data);
        return;
    }

    if (data[0] != 0x04 || data[1] != 0xFE) {
        // We don't know how to handle this report, ignore it
        return;
    }

    if (joystick) {
        HIDAPI_DriverFlydigi_HandleStatePacketV1(joystick, ctx, data, size);
    }
}

static void HIDAPI_DriverFlydigi_HandleStatePacketV2(SDL_Joystick *joystick, SDL_DriverFlydigi_Context *ctx, Uint8 *data, int size)
{
    Sint16 axis;
    Uint64 timestamp = SDL_GetTicksNS();

    Uint8 extra_button_index = SDL_GAMEPAD_NUM_BASE_FLYDIGI_BUTTONS;

    if (ctx->last_state[11] != data[11]) {
        Uint8 hat;

        switch (data[11] & 0x0F) {
        case 0x01u:
            hat = SDL_HAT_UP;
            break;
        case 0x02u | 0x01u:
            hat = SDL_HAT_RIGHTUP;
            break;
        case 0x02u:
            hat = SDL_HAT_RIGHT;
            break;
        case 0x02u | 0x04u:
            hat = SDL_HAT_RIGHTDOWN;
            break;
        case 0x04u:
            hat = SDL_HAT_DOWN;
            break;
        case 0x08u | 0x04u:
            hat = SDL_HAT_LEFTDOWN;
            break;
        case 0x08u:
            hat = SDL_HAT_LEFT;
            break;
        case 0x08u | 0x01u:
            hat = SDL_HAT_LEFTUP;
            break;
        default:
            hat = SDL_HAT_CENTERED;
            break;
        }
        SDL_SendJoystickHat(timestamp, joystick, 0, hat);

        SDL_SendJoystickButton(timestamp, joystick, SDL_GAMEPAD_BUTTON_SOUTH, ((data[11] & 0x10) != 0));
        SDL_SendJoystickButton(timestamp, joystick, SDL_GAMEPAD_BUTTON_EAST, ((data[11] & 0x20) != 0));
        SDL_SendJoystickButton(timestamp, joystick, SDL_GAMEPAD_BUTTON_BACK, ((data[11] & 0x40) != 0));
        SDL_SendJoystickButton(timestamp, joystick, SDL_GAMEPAD_BUTTON_WEST, ((data[11] & 0x80) != 0));
    }

    if (ctx->last_state[12] != data[12]) {
        SDL_SendJoystickButton(timestamp, joystick, SDL_GAMEPAD_BUTTON_NORTH, ((data[12] & 0x01) != 0));
        SDL_SendJoystickButton(timestamp, joystick, SDL_GAMEPAD_BUTTON_START, ((data[12] & 0x02) != 0));
        SDL_SendJoystickButton(timestamp, joystick, SDL_GAMEPAD_BUTTON_LEFT_SHOULDER, ((data[12] & 0x04) != 0));
        SDL_SendJoystickButton(timestamp, joystick, SDL_GAMEPAD_BUTTON_RIGHT_SHOULDER, ((data[12] & 0x08) != 0));
        SDL_SendJoystickButton(timestamp, joystick, SDL_GAMEPAD_BUTTON_LEFT_STICK, ((data[12] & 0x40) != 0));
        SDL_SendJoystickButton(timestamp, joystick, SDL_GAMEPAD_BUTTON_RIGHT_STICK, ((data[12] & 0x80) != 0));
    }

    if (ctx->last_state[13] != data[13]) {
        SDL_SendJoystickButton(timestamp, joystick, SDL_GAMEPAD_BUTTON_FLYDIGI_M1, ((data[13] & 0x04) != 0));
        SDL_SendJoystickButton(timestamp, joystick, SDL_GAMEPAD_BUTTON_FLYDIGI_M2, ((data[13] & 0x08) != 0));
        if (!ctx->has_single_paddles) {
            SDL_SendJoystickButton(timestamp, joystick, SDL_GAMEPAD_BUTTON_FLYDIGI_M3, ((data[13] & 0x10) != 0));
            SDL_SendJoystickButton(timestamp, joystick, SDL_GAMEPAD_BUTTON_FLYDIGI_M4, ((data[13] & 0x20) != 0));
        }
        if (ctx->has_cz) {
            SDL_SendJoystickButton(timestamp, joystick, extra_button_index++, ((data[13] & 0x01) != 0));
            SDL_SendJoystickButton(timestamp, joystick, extra_button_index++, ((data[13] & 0x02) != 0));
        }
        if (ctx->has_lmrm) {
            SDL_SendJoystickButton(timestamp, joystick, extra_button_index++, ((data[13] & 0x40) != 0));
            SDL_SendJoystickButton(timestamp, joystick, extra_button_index++, ((data[13] & 0x80) != 0));
        }
    } else {
        if (ctx->has_cz) {
            extra_button_index += 2;
        }
        if (ctx->has_lmrm) {
            extra_button_index += 2;
        }
    }

    if (ctx->last_state[14] != data[14]) {
        SDL_SendJoystickButton(timestamp, joystick, SDL_GAMEPAD_BUTTON_GUIDE, ((data[14] & 0x08) != 0));
        if (ctx->has_circle) {
            SDL_SendJoystickButton(timestamp, joystick, extra_button_index++, ((data[14] & 0x01) != 0));
        }
    }

    axis = LOAD16(data[3], data[4]);
    SDL_SendJoystickAxis(timestamp, joystick, SDL_GAMEPAD_AXIS_LEFTX, axis);
    axis = -LOAD16(data[5], data[6]);
    if (axis <= -32768) {
        axis = 32767;
    }
    SDL_SendJoystickAxis(timestamp, joystick, SDL_GAMEPAD_AXIS_LEFTY, axis);
    axis = LOAD16(data[7], data[8]);
    SDL_SendJoystickAxis(timestamp, joystick, SDL_GAMEPAD_AXIS_RIGHTX, axis);
    axis = -LOAD16(data[9], data[10]);
    if (axis <= -32768) {
        axis = 32767;
    }
    SDL_SendJoystickAxis(timestamp, joystick, SDL_GAMEPAD_AXIS_RIGHTY, axis);

#define READ_TRIGGER_AXIS(offset) \
    (Sint16)(((int)data[offset] * 257) - 32768)
    {
        axis = READ_TRIGGER_AXIS(15);
        SDL_SendJoystickAxis(timestamp, joystick, SDL_GAMEPAD_AXIS_LEFT_TRIGGER, axis);
        axis = READ_TRIGGER_AXIS(16);
        SDL_SendJoystickAxis(timestamp, joystick, SDL_GAMEPAD_AXIS_RIGHT_TRIGGER, axis);
    }
#undef READ_TRIGGER_AXIS

    if (ctx->sensors_enabled) {
        Uint64 sensor_timestamp;
        float values[3];

        // Advance the imu sensor time stamp by the report interval for this update
        sensor_timestamp = ctx->sensor_timestamp_ns;
        ctx->sensor_timestamp_ns += ctx->sensor_timestamp_step_ns;

        const float flGyroScale = ctx->gyroScale[0];
        values[0] = HIDAPI_RemapVal((float)LOAD16(data[17], data[18]), INT16_MIN, INT16_MAX, -flGyroScale, flGyroScale);
        values[1] = HIDAPI_RemapVal((float)LOAD16(data[21], data[22]), INT16_MIN, INT16_MAX, -flGyroScale, flGyroScale);
        values[2] = HIDAPI_RemapVal(-(float)LOAD16(data[19], data[20]), INT16_MIN, INT16_MAX, -flGyroScale, flGyroScale);
        SDL_SendJoystickSensor(timestamp, joystick, SDL_SENSOR_GYRO, sensor_timestamp, values, 3);

        const float flAccelScale = ctx->accelScale;
        values[0] = LOAD16(data[23], data[24]) * flAccelScale;  // Acceleration along pitch axis
        values[1] = LOAD16(data[27], data[28]) * flAccelScale;  // Acceleration along yaw axis
        values[2] = -LOAD16(data[25], data[26]) * flAccelScale; // Acceleration along roll axis
        SDL_SendJoystickSensor(timestamp, joystick, SDL_SENSOR_ACCEL, sensor_timestamp, values, 3);
    }

    SDL_memcpy(ctx->last_state, data, SDL_min(size, sizeof(ctx->last_state)));
}

static void HIDAPI_DriverFlydigi_HandleStatusUpdate(SDL_HIDAPI_Device *device, Uint8 *data, int size)
{
    // The status changed, see if we can acquire the controller now
    HIDAPI_DriverFlydigi_SendStatusRequest(device);
}

static bool VerifyChecksum(const Uint8 *data)
{
    Uint8 checksum = 0;

    // Sum the command and payload, skipping the two magic bytes.
    for (int i = 2; i < 31; ++i) {
        checksum += data[i];
    }
    return (checksum == data[31]);
}

static void HIDAPI_DriverFlydigi_HandlePacketV2(SDL_Joystick *joystick, SDL_DriverFlydigi_Context *ctx, Uint8 *data, int size)
{
    if (size > 0 && data[0] != 0x5A) {
        // If first byte is not 0x5A, it must be REPORT_ID, we need to remove it.
        ++data;
        --size;
    }
    if (size < 31 || data[0] != FLYDIGI_V2_MAGIC1 || data[1] != FLYDIGI_V2_MAGIC2) {
        // We don't know how to handle this report, ignore it
        return;
    }

    switch (data[2]) {
    case FLYDIGI_V2_CHECK_ARCHITECTURE_COMMAND:
        if (ctx->state == FLYDIGI_STATE_IDENTIFYING) {
            HIDAPI_DriverFlydigi_HandleArchitectureResponse(ctx->device, data);
        }
        break;
    case FLYDIGI_V2_GET_INFO_COMMAND:
        if (ctx->state == FLYDIGI_STATE_IDENTIFYING) {
            if (ctx->architecture_known) {
                HIDAPI_DriverFlydigi_HandleIdentityResponse(ctx->device, data);
            }
        } else if (joystick) {
            HIDAPI_DriverFlydigi_HandleInfoResponse(joystick, ctx, data, size);
        }
        break;
    case FLYDIGI_V2_SET_STATUS_COMMAND:
        HIDAPI_DriverFlydigi_HandleStatusUpdate(ctx->device, data, size);
        break;
    case FLYDIGI_V2_GET_STATUS_COMMAND:
        if (ctx->state == FLYDIGI_STATE_CHECKING_STATUS) {
            ctx->state = FLYDIGI_STATE_READY;
            ctx->init_timeout = 0;
        }
        if (ctx->state == FLYDIGI_STATE_READY) {
            HIDAPI_DriverFlydigi_HandleStatusResponse(ctx->device, data, size);
        }
        break;
    case FLYDIGI_V2_ACQUIRE_CONTROLLER_COMMAND:
        HIDAPI_DriverFlydigi_HandleAcquireResponse(ctx->device, data, size);
        break;
    case FLYDIGI_V2_INPUT_REPORT:
        // The shorter 31-byte reports don't include a checksum.
        if (size >= 32 && ctx->enable_checksum && !VerifyChecksum(data)) {
            return;
        }
        if (joystick) {
            HIDAPI_DriverFlydigi_HandleStatePacketV2(joystick, ctx, data, size);
        }
        break;
    default:
        // We don't recognize this command, ignore it
        break;
    }
}

static bool HIDAPI_DriverFlydigi_IsInputReport(SDL_HIDAPI_Device *device, const Uint8 *data, int size)
{
    if (device->vendor_id == USB_VENDOR_FLYDIGI_V1) {
        if (size >= 2 && data[0] == 0x04 && data[1] == 0xFE) {
            return true;
        }
    } else {
        if (size > 0 && data[0] != FLYDIGI_V2_MAGIC1) {
            // Skip the report ID
            ++data;
            --size;
        }
        if (size >= 31 && data[0] == FLYDIGI_V2_MAGIC1 && data[1] == FLYDIGI_V2_MAGIC2 && data[2] == FLYDIGI_V2_INPUT_REPORT) {
            return true;
        }
    }
    return false;
}

static bool HIDAPI_DriverFlydigi_UpdateDevice(SDL_HIDAPI_Device *device)
{
    SDL_DriverFlydigi_Context *ctx = (SDL_DriverFlydigi_Context *)device->context;
    SDL_Joystick *joystick = NULL;
    int size = 0;
    Uint64 now = SDL_GetTicks();

    if (device->num_joysticks > 0) {
        joystick = SDL_GetJoystickFromID(device->joysticks[0]);
    }

    switch (ctx->state) {
    case FLYDIGI_STATE_IDENTIFYING:
        if (now >= ctx->next_init_request) {
            if (device->vendor_id == USB_VENDOR_FLYDIGI_V1) {
                HIDAPI_DriverFlydigi_SendInfoRequestV1(device);
            } else if (ctx->architecture_known) {
                // We know the architecture, we're waiting for the info reply
                HIDAPI_DriverFlydigi_SendInfoRequest(device);
            } else {
                HIDAPI_DriverFlydigi_SendCheckArchitectureRequest(device);
            }
            ctx->next_init_request = HIDAPI_DriverFlydigi_GetNextInitRequest(ctx, now);
        }
        break;
    case FLYDIGI_STATE_CHECKING_STATUS:
        if (now >= ctx->next_init_request) {
            HIDAPI_DriverFlydigi_SendStatusRequest(device);
            ctx->next_init_request = HIDAPI_DriverFlydigi_GetNextInitRequest(ctx, now);
        }
        break;
    case FLYDIGI_STATE_READY:
        if (device->vendor_id == USB_VENDOR_FLYDIGI_V2 && joystick &&
            (!ctx->next_heartbeat || now >= ctx->next_heartbeat)) {
            HIDAPI_DriverFlydigi_SendAcquireRequest(device, true);
            HIDAPI_DriverFlydigi_SendInfoRequest(device);
            HIDAPI_DriverFlydigi_SendStatusRequest(device);
            ctx->next_heartbeat = now + FLYDIGI_ACQUIRE_CONTROLLER_HEARTBEAT_TIME;
        }
        break;
    default:
        break;
    }

    // The report rate varies with the controller, connection, firmware and controller state
    // (e.g. rumble), so read all the available reports and spread the sensor timestamp evenly
    // over the time since the last update.
    int num_reports = 0;
    int num_input_reports = 0;
    while (num_reports < FLYDIGI_MAX_REPORTS_PER_UPDATE &&
           (size = SDL_hid_read_timeout(device->dev, ctx->reports[num_reports], USB_PACKET_LENGTH, 0)) > 0) {
        ctx->report_sizes[num_reports] = size;

        if (HIDAPI_DriverFlydigi_IsInputReport(device, ctx->reports[num_reports], size)) {
            ++num_input_reports;
            ctx->last_input = now;
        }
        ++num_reports;
    }

    const Uint64 now_ns = SDL_GetTicksNS();
    if (num_input_reports > 0) {
        ctx->sensor_timestamp_step_ns = (now_ns - ctx->last_update_ns) / num_input_reports;
        if (ctx->sensor_timestamp_step_ns == 0) {
            ctx->sensor_timestamp_step_ns = 1;
        }
        ctx->sensor_timestamp_ns = ctx->last_update_ns + ctx->sensor_timestamp_step_ns;
    }
    ctx->last_update_ns = now_ns;

    for (int i = 0; i < num_reports; ++i) {
#ifdef DEBUG_FLYDIGI_PROTOCOL
        HIDAPI_DumpPacket("Flydigi packet: size = %d", ctx->reports[i], ctx->report_sizes[i]);
#endif
        if (device->vendor_id == USB_VENDOR_FLYDIGI_V1) {
            HIDAPI_DriverFlydigi_HandlePacketV1(joystick, ctx, ctx->reports[i], ctx->report_sizes[i]);
        } else {
            HIDAPI_DriverFlydigi_HandlePacketV2(joystick, ctx, ctx->reports[i], ctx->report_sizes[i]);
        }
    }

    HIDAPI_DriverFlydigi_UpdateRumble(ctx);

    if (ctx->init_timeout && now >= ctx->init_timeout) {
        ctx->init_timeout = 0;
        if (device->vendor_id == USB_VENDOR_FLYDIGI_V1) {
            // Some wireless dongles only answer the first info request after they're connected,
            // so use the controller without identification, guessing the type from the name
            HIDAPI_DriverFlydigi_UpdateDeviceIdentity(device);
            ctx->state = FLYDIGI_STATE_READY;
            HIDAPI_DriverFlydigi_SetAvailable(device, true);
        } else {
            // The controller isn't responding, let the Xbox endpoint be used until it does
            HIDAPI_DriverFlydigi_SetAvailable(device, false);
        }
    }

    if (device->vendor_id == USB_VENDOR_FLYDIGI_V2 && joystick) {
        // The Space Station service can stop input while third party apps are still allowed,
        // and acquiring again doesn't restore it, so release and re-acquire the controller.
        const int REACQUIRE_TIMEOUT_MS = 1000;
        const int REACQUIRE_INTERVAL_MS = 2000;
        if (now >= (ctx->last_input + REACQUIRE_TIMEOUT_MS) && now >= ctx->next_reacquire) {
            HIDAPI_DriverFlydigi_SendAcquireRequest(device, false);
            HIDAPI_DriverFlydigi_SendAcquireRequest(device, true);
            ctx->next_reacquire = now + REACQUIRE_INTERVAL_MS;
        }
    }

    if (size < 0 && device->num_joysticks > 0) {
        // Read error, device is disconnected
        HIDAPI_JoystickDisconnected(device, device->joysticks[0]);
    }
    return (size >= 0);
}

static void HIDAPI_DriverFlydigi_CloseJoystick(SDL_HIDAPI_Device *device, SDL_Joystick *joystick)
{
    // Don't unacquire the controller, someone else might be using it too.
    // The controller will automatically unacquire itself after a little while
    //HIDAPI_DriverFlydigi_SendAcquireRequest(device, false);
}

SDL_HIDAPI_DeviceDriver SDL_HIDAPI_DriverFlydigi = {
    .name = SDL_HINT_JOYSTICK_HIDAPI_FLYDIGI,
    .enabled = true,
    .RegisterHints = HIDAPI_DriverFlydigi_RegisterHints,
    .UnregisterHints = HIDAPI_DriverFlydigi_UnregisterHints,
    .IsEnabled = HIDAPI_DriverFlydigi_IsEnabled,
    .IsSupportedDevice = HIDAPI_DriverFlydigi_IsSupportedDevice,
    .InitDevice = HIDAPI_DriverFlydigi_InitDevice,
    .UpdateDevice = HIDAPI_DriverFlydigi_UpdateDevice,
    .OpenJoystick = HIDAPI_DriverFlydigi_OpenJoystick,
    .RumbleJoystick = HIDAPI_DriverFlydigi_RumbleJoystick,
    .RumbleJoystickTriggers = HIDAPI_DriverFlydigi_RumbleJoystickTriggers,
    .GetJoystickCapabilities = HIDAPI_DriverFlydigi_GetJoystickCapabilities,
    .SetJoystickSensorsEnabled = HIDAPI_DriverFlydigi_SetJoystickSensorsEnabled,
    .CloseJoystick = HIDAPI_DriverFlydigi_CloseJoystick,
};

#endif // SDL_JOYSTICK_HIDAPI_FLYDIGI

#endif // SDL_JOYSTICK_HIDAPI
