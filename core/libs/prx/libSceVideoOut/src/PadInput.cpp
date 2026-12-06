#include <algorithm>
#include <array>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string_view>
#include <filesystem>
#include <span>
#include <stdexcept>
#include <memory>
#include <string>
#include <utility>

#include "SDL.h"
#include "prx/libSceVideoOut/include/PadInput.hpp"
#include "prx/libSceVideoOut/include/DualSenseStatus.hpp"
#include "prx/libScePad/include/PadTriggerEffect.hpp"
#include "prx/libSceVideoOut/include/PadStatusSdl.hpp"
#include "prx/libSceVideoOut/include/DualSenseHaptics.hpp"
#include "prx/libc/include/PreciseWait.hpp"
#include "prx/libSceMouse/include/MouseState.hpp"
#include "prx/libSceVideoOut/include/DisplayWindow.hpp"
#include "prx/libSceAgcDriver/Execution/include/Presentation.hpp"
#include "prx/libSceAgcDriver/Execution/include/Driver.hpp"
#include "prx/libSceAgcDriver/Execution/include/PadStatusOverlay.hpp"
#include "prx/libScePad/include/PadState.hpp"
#include "prx/libScePad/include/PadInputTypes.hpp"
#include "prx/libScePad/include/PadRumbleIntensity.hpp"
#include "prx/libSceUserService/UserService.hpp"
#include "prx/libc/include/General.hpp"
#include <chrono>
#include <vector>

#include "prx/libSceIme/include/ImeInput.hpp"
#include "prx/libSceIme/include/ModalDialog.hpp"
#include "prx/libSceVideoOut/include/HostVolumeInput.hpp"
#include "prx/libScePad/include/HostVolumeSettings.hpp"
#include "prx/libScePad/include/HostVolumeControl.hpp"
#include "prx/libkernel/AppMetadata/include/AppMetadata.hpp"

namespace {

constexpr auto DefaultControllerButtons = [] {
    using Pad::PadButton;
    std::array<PadButton, SDL_CONTROLLER_BUTTON_MAX> buttons{};
    buttons[SDL_CONTROLLER_BUTTON_A] = PadButton::Cross;
    buttons[SDL_CONTROLLER_BUTTON_B] = PadButton::Circle;
    buttons[SDL_CONTROLLER_BUTTON_X] = PadButton::Square;
    buttons[SDL_CONTROLLER_BUTTON_Y] = PadButton::Triangle;
    buttons[SDL_CONTROLLER_BUTTON_BACK] = PadButton::TouchPad;
    buttons[SDL_CONTROLLER_BUTTON_START] = PadButton::Options;
    buttons[SDL_CONTROLLER_BUTTON_LEFTSTICK] = PadButton::L3;
    buttons[SDL_CONTROLLER_BUTTON_RIGHTSTICK] = PadButton::R3;
    buttons[SDL_CONTROLLER_BUTTON_LEFTSHOULDER] = PadButton::L1;
    buttons[SDL_CONTROLLER_BUTTON_RIGHTSHOULDER] = PadButton::R1;
    buttons[SDL_CONTROLLER_BUTTON_DPAD_UP] = PadButton::Up;
    buttons[SDL_CONTROLLER_BUTTON_DPAD_RIGHT] = PadButton::Right;
    buttons[SDL_CONTROLLER_BUTTON_DPAD_DOWN] = PadButton::Down;
    buttons[SDL_CONTROLLER_BUTTON_DPAD_LEFT] = PadButton::Left;
    buttons[SDL_CONTROLLER_BUTTON_TOUCHPAD] = PadButton::TouchPad;
    return buttons;
}();

void stopRumble(SDL_GameController* controller) {
    SDL_GameControllerRumble(controller, 0, 0, 0);
    if (SDL_GameControllerHasRumbleTriggers(controller) == SDL_TRUE) SDL_GameControllerRumbleTriggers(controller, 0, 0, 0);
}

bool publishInputMapping(Pad::InputMappingStore& mappings, const std::string& titleId) {
    Pad::InputConfiguration configuration;
    std::string error;
    if (!Pad::TryLoadInputMapping(titleId, configuration, error)) {
        APS5_LOG_ERR("Pad: input mapping reload rejected, the previous mapping stays active: %s", error.c_str());
        return false;
    }
    mappings.Publish(std::move(configuration));
    return true;
}

std::string appTitleId() {
    if (!std::filesystem::exists(ResolvePath_nid_no_patch("/app0/sce_sys/param.json")) && !std::filesystem::exists(ResolvePath_nid_no_patch("/app0/sce_sys/param.sfo"))) return {};
    const auto titleId = GetAppTitleId_nid_postfix();
    return std::string(titleId.value, std::find(titleId.value, titleId.value + sizeof(titleId.value), '\0'));
}

}

PadInput::PadInput() : PadInput(Pad::LoadInputMapping(appTitleId())) {
    HostVolumeConfigureFromEnvironment_nid_no_patch();
    startInputMappingWatch();
}

static_assert(PAD_MAX_CONTROLLERS == AgcDriver::PadStatusSlots, "the pad status panel lists one line per controller slot");
static_assert(PAD_MAX_CONTROLLERS == Pad::ControllerAssignmentSlots, "controller assignment must cover every pad slot");

PadInput::PadInput(Pad::InputConfiguration configuration) : mappings(std::move(configuration)), appliedMapping(mappings.Snapshot()), keyboardMouse(*appliedMapping), gyro(GyroAim::FromEnvironment()), statusProvider{[this] { return statusSnapshot(); }}, port0Mode(PadScriptActive_nid_postfix() ? Port0Presence::Mode::Default : Port0Presence::ConfiguredMode()), port0(port0Mode, false) {
    static_cast<void>(Pad::RumblePercent());
    static_cast<void>(Pad::RumblePausesOnFocusLoss());
    identifyMode = Pad::IdentifyModeFromEnvironment();
    for (int player = 0; player < PAD_MAX_CONTROLLERS; ++player) {
        if (controllerAssignment.Configured(player)) seats.Reserve(player);
    }
    if (gyro) {
        APS5_LOG_OUT("Pad: gyro aiming on (sensitivity %.1f, deadzone %.0f deg/s, %s)", gyro->sensitivity, gyro->deadzone,
            gyro->activation == GyroAim::Activation::Always ? "always" : gyro->activation == GyroAim::Activation::WhileL2 ? "while L2 is held" : "while touching");
    }
    for (auto& channel : RemotePad::OpenAllFromEnvironment()) remotes.push_back(Remote{std::move(channel)});
    openAvailableControllers();
    port0 = Port0Presence::Presence(port0Mode, port0Bound());
    if (port0Mode == Port0Presence::Mode::Controller) applyPort0(port0.Connected());
}

PadInput::~PadInput() {
    mappingWatchStop = true;
    if (mappingWatchThread.joinable()) mappingWatchThread.join();
    closeHaptics();
    for (auto& controller : controllers) {
        closeStatus(controller);
        SDL_GameControllerClose(controller.handle);
    }
    if (controllerSubsystem) SDL_QuitSubSystem(SDL_INIT_GAMECONTROLLER);
}

void PadInput::openAvailableControllers() {
    SDL_SetHint(SDL_HINT_JOYSTICK_ALLOW_BACKGROUND_EVENTS, "1");
    SDL_SetHint(SDL_HINT_JOYSTICK_HIDAPI_PS5_RUMBLE, "1");
    if (SDL_InitSubSystem(SDL_INIT_GAMECONTROLLER) != 0) {
        APS5_LOG_ERR("Pad: SDL game controller init failed: %s", SDL_GetError());
        return;
    }
    controllerSubsystem = true;
    for (int deviceIndex = 0; deviceIndex < SDL_NumJoysticks(); ++deviceIndex) openController(deviceIndex);
}

void PadInput::openController(int deviceIndex) {
    if (!SDL_IsGameController(deviceIndex)) return;
    const SDL_JoystickID id = SDL_JoystickGetDeviceInstanceID(deviceIndex);
    if (std::any_of(controllers.begin(), controllers.end(), [id](const Controller& controller) { return controller.id == id; })) return;
    SDL_GameController* handle = SDL_GameControllerOpen(deviceIndex);
    if (handle == nullptr) {
        APS5_LOG_ERR("Pad: could not open game controller %d: %s", deviceIndex, SDL_GetError());
        return;
    }
    // Upstream's per-player serials (ANYPS5_PAD_PLAYER_<n>_SERIAL): a configured controller takes its
    // player's seat on first use and the others pass over it; a second controller with a live serial is refused.
    const char* controllerSerial = SDL_GameControllerGetSerial(handle);
    const std::string serial = controllerSerial != nullptr ? controllerSerial : "";
    const char* logSerial = std::getenv("ANYPS5_PAD_LOG_CONTROLLER_SERIAL");
    if (logSerial != nullptr && std::strcmp(logSerial, "1") == 0) {
        APS5_LOG_OUT("Pad: SDL controller %d serial: %s", deviceIndex, serial.empty() ? "<unavailable>" : serial.c_str());
    }
    if (!serial.empty() && std::any_of(controllers.begin(), controllers.end(), [&serial](const Controller& open) { return open.serial == serial; })) {
        SDL_GameControllerClose(handle);
        return;
    }
    const char* name = SDL_GameControllerName(handle);
    APS5_LOG_OUT("Pad: connected game controller: %s (type %d, sensors accel=%d gyro=%d, touchpads=%d, led=%d, trigger rumble=%d)",
        name != nullptr ? name : "unknown", static_cast<int>(SDL_GameControllerGetType(handle)),
        SDL_GameControllerHasSensor(handle, SDL_SENSOR_ACCEL) == SDL_TRUE, SDL_GameControllerHasSensor(handle, SDL_SENSOR_GYRO) == SDL_TRUE,
        SDL_GameControllerGetNumTouchpads(handle), SDL_GameControllerHasLED(handle) == SDL_TRUE, SDL_GameControllerHasRumbleTriggers(handle) == SDL_TRUE);
    Controller controller;
    controller.handle = handle;
    controller.id = SDL_JoystickInstanceID(SDL_GameControllerGetJoystick(handle));
    controller.kind = PadKindFromSdl(SDL_GameControllerGetType(handle));
    controller.name = name != nullptr ? name : "";
    controller.serial = serial;
    controller.reserved = controllerAssignment.ConfiguredSlot(serial);
    controllers.push_back(std::move(controller));
    openStatus(controllers.back());
    enableSensors(controllers.back(), true);
}

void PadInput::enableSensors(Controller& controller, bool wanted) {
    controller.sensors = wanted;
    const SDL_bool on = wanted ? SDL_TRUE : SDL_FALSE;
    if (SDL_GameControllerHasSensor(controller.handle, SDL_SENSOR_ACCEL) == SDL_TRUE) SDL_GameControllerSetSensorEnabled(controller.handle, SDL_SENSOR_ACCEL, on);
    if (SDL_GameControllerHasSensor(controller.handle, SDL_SENSOR_GYRO) == SDL_TRUE) SDL_GameControllerSetSensorEnabled(controller.handle, SDL_SENSOR_GYRO, on);
}

// Upstream's DualSense trigger state report, per controller: it goes to the port of the player the
// controller is seated as (a helper's and an unseated controller's are read and dropped).
void PadInput::openStatus(Controller& controller) {
    if (controller.handle == nullptr || SDL_GameControllerGetType(controller.handle) != SDL_CONTROLLER_TYPE_PS5) return;
    const char* path = SDL_GameControllerPath(controller.handle);
    if (path == nullptr) return;
    controller.statusHid = SDL_hid_open_path(path, 0);
    if (controller.statusHid == nullptr) {
        APS5_LOG_ERR("Pad: could not open the DualSense trigger state report (%s): %s", controller.name.c_str(), SDL_GetError());
    }
}

void PadInput::pollStatus(Controller& controller) {
    if (controller.statusHid == nullptr) return;
    const int player = controller.helping ? -1 : seats.Of(static_cast<std::uint32_t>(controller.id));
    std::array<std::uint8_t, 78> report{};
    while (true) {
        const int read = SDL_hid_read_timeout(controller.statusHid, report.data(), report.size(), 0);
        if (read == 0) return;
        if (read < 0) {
            APS5_LOG_ERR("Pad: could not read the DualSense trigger state report (%s): %s", controller.name.c_str(), SDL_GetError());
            closeStatus(controller);
            return;
        }
        DualSenseStatus::TriggerStatus status;
        if (!DualSenseStatus::Parse(report.data(), static_cast<std::size_t>(read), status)) continue;
        if (player >= 0 && player < PAD_MAX_CONTROLLERS) PadPublishTriggerStatus_nid_postfix(player, status.leftEffect, status.leftStatus, status.rightEffect, status.rightStatus);
    }
}

void PadInput::closeStatus(Controller& controller) {
    const int player = controller.helping ? -1 : seats.Of(static_cast<std::uint32_t>(controller.id));
    if (player >= 0 && player < PAD_MAX_CONTROLLERS) PadClearTriggerStatus_nid_postfix(player);
    if (controller.statusHid == nullptr) return;
    SDL_hid_close(controller.statusHid);
    controller.statusHid = nullptr;
}

void PadInput::openHaptics(SDL_GameController* controller) {
    if (controller == nullptr || SDL_GameControllerGetType(controller) != SDL_CONTROLLER_TYPE_PS5) return;
    const char* path = SDL_GameControllerPath(controller);
    if (path == nullptr) return;
    bool bluetooth = false;
    SDL_hid_device_info* devices = SDL_hid_enumerate(0x054c, 0);
    for (auto* device = devices; device != nullptr; device = device->next) {
        if (device->path != nullptr && std::strcmp(device->path, path) == 0) bluetooth = device->interface_number == -1;
    }
    SDL_hid_free_enumeration(devices);
    if (!bluetooth) return;
    haptics = SDL_hid_open_path(path, 0);
    if (haptics == nullptr) {
        APS5_LOG_ERR("Pad: could not open the Bluetooth DualSense for haptics: %s", SDL_GetError());
        return;
    }
    hapticsRunning = true;
    PadSetHapticStreamOpen_nid_postfix(true);
    hapticsThread = std::thread([this] { streamHaptics(); });
    APS5_LOG_CHARS_OUT("Pad: vibration ports play on the Bluetooth DualSense as haptics reports");
}

void PadInput::streamHaptics() {
    std::uint8_t sequence = 0;
    std::uint8_t counter = 0;
    const auto write = [this](std::span<const std::uint8_t> report) {
        if (SDL_hid_write(haptics, report.data(), report.size()) >= 0) return true;
        APS5_LOG_ERR("Pad: a Bluetooth DualSense haptics report failed (%s); haptics stop until the controller reconnects", SDL_GetError());
        hapticsRunning = false;
        return false;
    };
    if (!write(DualSenseHaptics::PowerReport(sequence++))) return;
    auto next = std::chrono::steady_clock::now() - DualSenseHaptics::ReportInterval;
    while (hapticsRunning) {
        std::array<std::int8_t, DualSenseHaptics::SamplesBytes> samples{};
        if (!PadWaitTakeHapticBlock_nid_postfix(samples.data(), 50)) continue;
        if (std::all_of(samples.begin(), samples.end(), [](std::int8_t sample) { return sample == 0; })) continue;
        next = DualSenseHaptics::NextReport(next, std::chrono::steady_clock::now());
        PreciseSleepUntil(next);
        if (const auto due = hapticsReconfigureAt.load(); due != 0 && std::chrono::steady_clock::now().time_since_epoch().count() >= due) {
            hapticsReconfigureAt = 0;
            if (!write(DualSenseHaptics::PowerReport(sequence++))) return;
        }
        if (!write(DualSenseHaptics::Report(sequence++, counter++, samples))) return;
    }
}

void PadInput::closeHaptics() {
    if (haptics == nullptr) return;
    PadSetHapticStreamOpen_nid_postfix(false);
    hapticsRunning = false;
    if (hapticsThread.joinable()) hapticsThread.join();
    SDL_hid_close(haptics);
    haptics = nullptr;
    hapticsController = -1;
    hapticsRumbled = false;
    hapticsReconfigureAt = 0;
}

void PadInput::closeController(SDL_JoystickID id) {
    const auto found = std::find_if(controllers.begin(), controllers.end(), [id](const Controller& controller) { return controller.id == id; });
    if (found == controllers.end()) return;
    closeStatus(*found);
    if (found->id == hapticsController) closeHaptics();
    SDL_GameControllerClose(found->handle);
    controllers.erase(found);
    leave(static_cast<std::uint32_t>(id));
}

// A device gives its player back; another player's pad disconnects, the first player's stays.
void PadInput::leave(std::uint32_t device) {
    const int player = seats.Leave(device);
    if (player <= 0) return;
    PadSetPortConnected_nid_postfix(player, false);
    published[static_cast<std::size_t>(player)] = false;
    APS5_LOG_OUT("Pad: player %d left", player + 1);
}

// The pad status panel (upstream's slots): one line per player, from the controller seated there.
AgcDriver::PadStatusSnapshot PadInput::statusSnapshot() const {
    AgcDriver::PadStatusSnapshot snapshot;
    for (const auto& controller : controllers) {
        if (controller.helping) continue;
        const int player = seats.Of(static_cast<std::uint32_t>(controller.id));
        if (player < 0 || player >= static_cast<int>(AgcDriver::PadStatusSlots)) continue;
        auto& status = snapshot.slots[static_cast<std::size_t>(player)];
        status.connected = true;
        status.kind = controller.kind;
        status.name = controller.name;
        status.power = PadPowerFromSdl(SDL_JoystickCurrentPowerLevel(SDL_GameControllerGetJoystick(controller.handle)));
    }
    return snapshot;
}

void PadInput::reportStatus() {
    AgcDriverPadStatusPoll_nid_postfix(&statusProvider);
}

// ANYPS5_PAD_PORT0_STATE=controller: the first player's port follows a controller. Upstream binds
// the first controller to slot 0 at once; here it is the device seated as the first player, or a
// connected controller that has not taken a seat yet (it takes the first player's on its first press).
bool PadInput::port0Bound() const {
    if (seats.Held(0)) return true;
    return std::any_of(controllers.begin(), controllers.end(), [this](const Controller& controller) {
        return !controller.helping && seats.Of(static_cast<std::uint32_t>(controller.id)) < 0;
    });
}

void PadInput::applyPort0(bool connected) {
    PadSetPortConnected_nid_postfix(0, connected);
    UserServiceSetUserConnected_nid_postfix(0, connected);
}

void PadInput::updatePort0() {
    if (const auto change = port0.Observe(port0Bound(), std::chrono::steady_clock::now())) applyPort0(*change);
}

// ANYPS5_PAD_IDENTIFY: a controller pulses its player number once it is that player's, when it
// takes the seat or starts to help the first player (upstream pulses at connect, by slot).
void PadInput::identify(Controller& controller, int player) {
    if (identifyMode == Pad::IdentifyMode::Off || player < 0) return;
    if (SDL_GameControllerHasRumble(controller.handle) != SDL_TRUE) {
        APS5_LOG_OUT("Pad: identify pulse skipped for player %d: the controller has no rumble support", player + 1);
        return;
    }
    controller.identify.Bind(std::chrono::steady_clock::now(), static_cast<unsigned>(player) + 1, identifyMode);
}

// Gyro aiming: the device's turn on its right stick, each device with its own gravity.
PadInputState PadInput::aimed(std::optional<GyroAim::Aim>& aim, std::chrono::steady_clock::time_point& at, const PadInputState& state) {
    if (!gyro) return state;
    if (!aim) aim.emplace(*gyro);
    const auto now = std::chrono::steady_clock::now();
    const double seconds = at == std::chrono::steady_clock::time_point{} ? 0.0 : std::chrono::duration<double>(now - at).count();
    at = now;
    return aim->Apply(state, std::min(seconds, 0.25));
}

void PadInput::sampleControllers() {
    for (auto& controller : controllers) {
        controller.state = sampleController(controller.handle);
        controller.aimed = aimed(controller.aim, controller.aimedAt, controller.state);
        if (controller.helping) continue;
        const auto id = static_cast<std::uint32_t>(controller.id);
        const bool seated = seats.Of(id) >= 0;
        if (!seated && RemotePad::Wants(controller.state) && RemotePad::Helps(controllersHelp, seats.Held(0))) {
            controller.helping = true;
            controller.outputPending = true;
            controller.lightBar.Reset();
            controller.triggerEffect.Reset();
            APS5_LOG_OUT("Pad: game controller helps player %d", 1);
            identify(controller, 0);
            continue;
        }
        const int player = controller.reserved >= 0 ? seats.Claim(id, RemotePad::Wants(controller.state), controller.reserved) : seats.Seat(id, RemotePad::Wants(controller.state));
        if (!seated && player >= 0) {
            controller.outputPending = true;
            controller.lightBar.Reset();
            controller.triggerEffect.Reset();
            APS5_LOG_OUT("Pad: game controller is player %d", player + 1);
            identify(controller, player);
        }
    }
}

// The player whose pad a controller feeds: its seat, or the first player's while it helps.
int PadInput::playerOf(const Controller& controller) const {
    return controller.helping ? 0 : seats.Of(static_cast<std::uint32_t>(controller.id));
}

// Controllers help the first player (AssistControllers) or are players of their own again: one
// that holds player 2 to 4 gives it up to help, and helpers take a seat on their next press.
void PadInput::setControllersHelp(bool help) {
    if (help == controllersHelp) return;
    controllersHelp = help;
    APS5_LOG_OUT("Pad: the launcher says other controllers %s player 1", help ? "help" : "no longer help");
    for (auto& controller : controllers) {
        const auto id = static_cast<std::uint32_t>(controller.id);
        if (help && seats.Of(id) > 0) {
            leave(id);
            controller.helping = true;
        } else if (!help) {
            controller.helping = false;
        }
        controller.outputPending = true;
        controller.lightBar.Reset();
        controller.triggerEffect.Reset();
    }
}

void PadInput::answer(Remote& remote, int player) {
    if (!remote.last) return;
    auto output = player >= 0 ? outputs[static_cast<std::size_t>(player)].state : PadOutputState{};
    if (player > 0 && !output.lightBarValid) {
        const auto color = RemotePad::PlayerColor(player);
        output.lightBarValid = true;
        std::copy(color.begin(), color.end(), output.lightBar);
    }
    remote.channel->Answer(*remote.last, output);
}

void PadInput::applyOutput() {
    for (int player = 0; player < PAD_MAX_CONTROLLERS; ++player) {
        auto& output = outputs[static_cast<std::size_t>(player)];
        PadOutputState fetched;
        if (!PadFetchOutputForPort_nid_postfix(player, &output.sequence, &fetched)) continue;
        const bool motionChanged = fetched.motionEnabled != output.state.motionEnabled;
        output.state = fetched;
        for (auto& controller : controllers) {
            if (playerOf(controller) != player) continue;
            controller.outputPending = true;
            if (motionChanged) enableSensors(controller, sensorsWanted(fetched.motionEnabled));
        }
        for (std::size_t channel = 0; channel < remotes.size(); ++channel) {
            const bool helps = player == 0 && remotes[channel].helping;
            if (helps || seats.Of(RemotePad::RemoteDevice(channel)) == player) answer(remotes[channel], player);
        }
    }
    for (auto& controller : controllers) {
        const int player = playerOf(controller);
        if (player >= 0 && controller.sensors != sensorsWanted(outputs[static_cast<std::size_t>(player)].state.motionEnabled)) {
            enableSensors(controller, sensorsWanted(outputs[static_cast<std::size_t>(player)].state.motionEnabled));
        }
        applyOutput(controller, player >= 0 ? outputs[static_cast<std::size_t>(player)].state : PadOutputState{}, player);
    }
}

void PadInput::applyOutput(Controller& pad, const PadOutputState& outputState, int player) {
    SDL_GameController* controller = pad.handle;
    const auto now = std::chrono::steady_clock::now();
    const bool isPs5 = SDL_GameControllerGetType(controller) == SDL_CONTROLLER_TYPE_PS5;
    const auto large = std::max(outputState.vibrationLarge, outputState.audioVibrationLarge);
    const auto small = std::max(outputState.vibrationSmall, outputState.audioVibrationSmall);
    const unsigned rumblePercent = Pad::RumblePercent();
    const auto motors = Pad::MakeRumbleCommand(large, small, rumblePercent, 2000);
    const auto triggers = Pad::MakeRumbleCommand(outputState.trigger[0].fallback, outputState.trigger[1].fallback, rumblePercent, 2000);
    const bool rumbling = motors.Active();
    const bool triggerRumble = triggers.Active();
    const bool triggerTouched = outputState.triggerTouched[0] || outputState.triggerTouched[1];
    TriggerEffectCache::Effect effect{};
    if (isPs5 && triggerTouched) effect = PadTriggerEffect::Build(outputState);
    const bool effectPending = isPs5 && triggerTouched && pad.triggerEffect.NeedsSend(effect);
    // Upstream streams haptics to its slot 0 controller; here the first player's own controller.
    if (player == 0 && !pad.helping && haptics == nullptr && !pad.hapticsTried) {
        pad.hapticsTried = true;
        openHaptics(controller);
        if (haptics != nullptr) hapticsController = pad.id;
    }
    if (SDL_GameControllerHasLED(controller) == SDL_TRUE) {
        const LightBarPacer::Color color = outputState.lightBarValid
            ? LightBarPacer::Color{outputState.lightBar[0], outputState.lightBar[1], outputState.lightBar[2]}
            : RemotePad::PlayerColor(std::max(player, 0));
        if (pad.lightBar.Due(color, now)) pad.lightBar.Result(color, now, SDL_GameControllerSetLED(controller, color[0], color[1], color[2]) == 0);
    }
    // Upstream's ANYPS5_RUMBLE_ON_FOCUS_LOSS: the motors stop while the window has no focus.
    const bool suppressed = Pad::RumbleSuppressed(Pad::RumblePausesOnFocusLoss(), HostVolumeFocused_nid_no_patch());
    if (suppressed && pad.rumbleLive) {
        stopRumble(controller);
        pad.rumbleLive = false;
    }
    const bool titleActive = suppressed || pad.outputPending || rumbling || triggerRumble;
    if (pad.identify.Tick(now, titleActive, rumblePercent, [controller](std::uint16_t low, std::uint16_t high, std::uint32_t durationMs) {
            SDL_GameControllerRumble(controller, low, high, durationMs);
        })) return;
    if (!pad.outputPending) {
        if (effectPending || ((rumbling || (triggerRumble && !isPs5)) && now >= pad.nextRumbleRefresh)) pad.outputPending = true;
        else return;
    }
    if (!suppressed) {
        pad.outputPending = false;
        pad.nextRumbleRefresh = now + std::chrono::milliseconds(700);
        SDL_GameControllerRumble(controller, motors.low, motors.high, motors.durationMs);
        pad.rumbleLive = rumbling || triggerRumble;
    }
    if (pad.id == hapticsController && haptics != nullptr) {
        if (hapticsRumbled && !rumbling) hapticsReconfigureAt = (now + DualSenseHaptics::RumbleSettle).time_since_epoch().count();
        hapticsRumbled = rumbling;
    }
    if (triggerTouched) {
        if (isPs5) {
            if (pad.triggerEffect.NeedsSend(effect)) {
                pad.triggerEffect.Result(effect, SDL_GameControllerSendEffect(controller, effect.data(), static_cast<int>(effect.size())) == 0);
            }
        } else if (!suppressed && SDL_GameControllerHasRumbleTriggers(controller) == SDL_TRUE) {
            SDL_GameControllerRumbleTriggers(controller, triggers.low, triggers.high, triggers.durationMs);
        }
    }
}

bool PadInput::applyMappingSnapshot() {
    auto snapshot = mappings.Snapshot();
    if (snapshot == appliedMapping) return false;
    appliedMapping = snapshot;
    keyboardMouse.Replace(*snapshot);
    // publish() sends each controller's aimed state, so it is redone from the newly mapped one.
    for (auto& controller : controllers) {
        controller.state = sampleController(controller.handle);
        controller.aimed = aimed(controller.aim, controller.aimedAt, controller.state);
    }
    static_cast<void>(keyboardMouse.PadChordRequests(firstPlayerControllerButtons()));
    return true;
}

// Upstream's pad chords read its slot 0 controller; here the controllers that drive the first player
// (the one seated there and every helper).
std::uint32_t PadInput::firstPlayerControllerButtons() const {
    std::uint32_t buttons = 0;
    for (const auto& controller : controllers) {
        if (playerOf(controller) == 0) buttons |= controller.state.buttons;
    }
    return buttons;
}

void PadInput::reloadInputMapping() {
    if (!publishInputMapping(mappings, appTitleId())) return;
    applyMappingSnapshot();
    APS5_LOG_CHARS_OUT("Pad: input mapping reloaded");
}

void PadInput::startInputMappingWatch() {
    const char* enabled = std::getenv("ANYPS5_INPUT_WATCH");
    if (enabled == nullptr || std::string_view(enabled) != "1") return;
    auto titleId = appTitleId();
    auto watch = Pad::InputMappingWatch(Pad::InputMappingFileStamp(titleId));
    mappingWatchThread = std::thread([this, titleId = std::move(titleId), watch = std::move(watch)]() mutable {
        watchInputMapping(titleId, std::move(watch));
    });
    APS5_LOG_CHARS_OUT("Pad: watching the input mapping for changes (ANYPS5_INPUT_WATCH=1)");
}

void PadInput::watchInputMapping(std::string titleId, Pad::InputMappingWatch watch) {
    while (!mappingWatchStop) {
        for (int slice = 0; slice < 10 && !mappingWatchStop; ++slice) std::this_thread::sleep_for(std::chrono::milliseconds(100));
        if (mappingWatchStop) return;
        if (!watch.Poll(Pad::InputMappingFileStamp(titleId))) continue;
        if (publishInputMapping(mappings, titleId)) APS5_LOG_CHARS_OUT("Pad: input mapping reloaded from a file change");
    }
}

void PadInput::setMouseMode(bool enabled) {
    SDL_SetHint(SDL_HINT_MOUSE_RELATIVE_MODE_WARP, "0");
    SDL_SetHint(SDL_HINT_MOUSE_RELATIVE_SYSTEM_SCALE, "0");
    if (SDL_SetRelativeMouseMode(enabled ? SDL_TRUE : SDL_FALSE) != 0) throw std::runtime_error(std::string("Pad: relative mouse mode failed: ") + SDL_GetError());
    keyboardMouse.SetMouseMode(enabled);
}

void PadInput::pauseMouseMode() {
    setMouseMode(false);
    mouseModePaused = true;
    AgcDriverPadStatusMouseMode_nid_postfix(nullptr, false);
}

void PadInput::showMouseModeStatus() const {
    const auto* shortcut = keyboardMouse.MouseModeShortcut(MouseIsOpen_nid_no_patch());
    AgcDriverPadStatusMouseMode_nid_postfix(shortcut, keyboardMouse.MouseMode());
}

PadInputState PadInput::sampleController(SDL_GameController* controller) const {
    PadInputState result;
    if (controller == nullptr) return result;
    const auto type = SDL_GameControllerGetType(controller);
    const bool hasPlayStationLayout = type == SDL_CONTROLLER_TYPE_PS4 || type == SDL_CONTROLLER_TYPE_PS5;
    bool touchpadButtonPressed = false;
    for (std::size_t index = 0; index < DefaultControllerButtons.size(); ++index) {
        const auto source = static_cast<SDL_GameControllerButton>(index);
        const auto defaultButton = source == SDL_CONTROLLER_BUTTON_BACK && hasPlayStationLayout
            ? Pad::PadButton::None : DefaultControllerButtons[index];
        const auto button = appliedMapping->controllerButtons[index].value_or(defaultButton);
        if (button == Pad::PadButton::None || SDL_GameControllerGetButton(controller, source) == 0) continue;
        result.buttons |= static_cast<std::uint32_t>(button);
        touchpadButtonPressed |= button == Pad::PadButton::TouchPad && source != SDL_CONTROLLER_BUTTON_TOUCHPAD;
    }

    const auto triggerValue = [controller](SDL_GameControllerAxis axis) {
        const auto value = std::clamp<int>(SDL_GameControllerGetAxis(controller, axis), 0, 32767);
        return static_cast<std::uint8_t>((value * 255 + 16383) / 32767);
    };
    result.analogButtonsL2 = (result.buttons & static_cast<std::uint32_t>(Pad::PadButton::L2)) != 0
        ? 255 : triggerValue(SDL_CONTROLLER_AXIS_TRIGGERLEFT);
    result.analogButtonsR2 = (result.buttons & static_cast<std::uint32_t>(Pad::PadButton::R2)) != 0
        ? 255 : triggerValue(SDL_CONTROLLER_AXIS_TRIGGERRIGHT);
    if (result.analogButtonsL2 != 0) result.buttons |= static_cast<std::uint32_t>(Pad::PadButton::L2);
    if (result.analogButtonsR2 != 0) result.buttons |= static_cast<std::uint32_t>(Pad::PadButton::R2);

    const auto stick = [controller](SDL_GameControllerAxis xAxis, SDL_GameControllerAxis yAxis, int deadzonePercent) {
        return Pad::StickWithDeadzone(SDL_GameControllerGetAxis(controller, xAxis), SDL_GameControllerGetAxis(controller, yAxis), deadzonePercent);
    };
    const auto left = stick(SDL_CONTROLLER_AXIS_LEFTX, SDL_CONTROLLER_AXIS_LEFTY, keyboardMouse.Configuration().settings.leftStickDeadzonePercent);
    const auto right = stick(SDL_CONTROLLER_AXIS_RIGHTX, SDL_CONTROLLER_AXIS_RIGHTY, keyboardMouse.Configuration().settings.rightStickDeadzonePercent);
    result.sticks = {left[0], left[1], right[0], right[1]};
    switch (type) {
        case SDL_CONTROLLER_TYPE_PS5: result.deviceKind = 1; break;
        case SDL_CONTROLLER_TYPE_PS4: result.deviceKind = 2; break;
        default: result.deviceKind = 3; break;
    }
    if (SDL_GameControllerIsSensorEnabled(controller, SDL_SENSOR_ACCEL) == SDL_TRUE && SDL_GameControllerIsSensorEnabled(controller, SDL_SENSOR_GYRO) == SDL_TRUE) {
        float accel[3];
        float gyro[3];
        if (SDL_GameControllerGetSensorData(controller, SDL_SENSOR_ACCEL, accel, 3) == 0 && SDL_GameControllerGetSensorData(controller, SDL_SENSOR_GYRO, gyro, 3) == 0) {
            result.hasMotion = true;
            for (int i = 0; i < 3; ++i) { result.accel[i] = accel[i]; result.gyro[i] = gyro[i]; }
        }
    }
    if (SDL_GameControllerGetNumTouchpads(controller) > 0) {
        for (int finger = 0; finger < 2; ++finger) {
            Uint8 down = 0;
            float x = 0.0f;
            float y = 0.0f;
            float pressure = 0.0f;
            if (SDL_GameControllerGetTouchpadFinger(controller, 0, finger, &down, &x, &y, &pressure) != 0 || down == 0) continue;
            result.touch[finger].active = true;
            result.touch[finger].x = static_cast<std::uint16_t>(std::clamp(x, 0.0f, 1.0f) * (kTouchPadWidth - 1));
            result.touch[finger].y = static_cast<std::uint16_t>(std::clamp(y, 0.0f, 1.0f) * (kTouchPadHeight - 1));
        }
    }
    if (touchpadButtonPressed && !result.touch[0].active && !result.touch[1].active) {
        result.touch[0] = {true, kTouchPadWidth / 2, kTouchPadHeight / 2, 0};
    }
    return result;
}

void PadInput::HandleEvent(const SDL_Event& event, DisplayWindow& window) {
    if (applyMappingSnapshot()) publish(window.FrameNumber());
    if (event.type == SDL_CONTROLLERDEVICEADDED) {
        openController(event.cdevice.which);
        return;
    }
    if (event.type == SDL_CONTROLLERDEVICEREMOVED) {
        closeController(event.cdevice.which);
        publish(window.FrameNumber());
        return;
    }
    if (event.type == SDL_CONTROLLERBUTTONDOWN || event.type == SDL_CONTROLLERBUTTONUP ||
        event.type == SDL_CONTROLLERAXISMOTION || event.type == SDL_CONTROLLERDEVICEREMAPPED) {
        sampleControllers();
        const bool trigger = event.type == SDL_CONTROLLERAXISMOTION &&
            (event.caxis.axis == SDL_CONTROLLER_AXIS_TRIGGERLEFT || event.caxis.axis == SDL_CONTROLLER_AXIS_TRIGGERRIGHT);
        if (event.type == SDL_CONTROLLERBUTTONDOWN || event.type == SDL_CONTROLLERBUTTONUP || trigger) dispatchPadChords(window);
        publish(window.FrameNumber());
        return;
    }
    if (event.type == SDL_WINDOWEVENT) {
        if (keyboardMouse.HandleEvent(event, std::chrono::steady_clock::now()).releaseMouse) pauseMouseMode();
        HostVolume volume;
        if (window.Handle() != nullptr && ApplyHostFocusEvent(event, SDL_GetWindowID(window.Handle()), &volume)) APS5_LOG_ERR("%s", HostVolumeMessage(volume).c_str());
        publish(window.FrameNumber());
        return;
    }
    // APS5_NO_PAD_INPUT=1 keeps a measurement run from reacting to keys or mouse buttons that reach
    // its window (a stray press advances the title into another stage).
    static const bool ignoreInput = std::getenv("APS5_NO_PAD_INPUT") != nullptr;
    const bool input = event.type == SDL_MOUSEWHEEL || event.type == SDL_MOUSEMOTION || event.type == SDL_KEYDOWN || event.type == SDL_KEYUP ||
        event.type == SDL_MOUSEBUTTONDOWN || event.type == SDL_MOUSEBUTTONUP;
    if (!input || ignoreInput) return;
    if (event.type == SDL_KEYDOWN && ImeCapturesKeyboard_nid_postfix()) return;
    if (event.type != SDL_KEYUP && event.type != SDL_MOUSEBUTTONUP && ModalDialogCapturesInput_nid_postfix()) return;
    keyboardMouse.SetTitleReadsMouse(MouseIsOpen_nid_no_patch());
    static const bool mouseTouchpad = std::getenv("ANYPS5_MOUSE_TOUCHPAD") != nullptr && std::string_view(std::getenv("ANYPS5_MOUSE_TOUCHPAD")) == "1";
    keyboardMouse.SetMouseTouchpad(mouseTouchpad);
    static const bool mouseGyro = std::getenv("ANYPS5_MOUSE_GYRO") != nullptr && std::string_view(std::getenv("ANYPS5_MOUSE_GYRO")) == "1";
    keyboardMouse.SetMouseGyro(mouseGyro);
    int viewportWidth = 0;
    int viewportHeight = 0;
    if (window.Handle() != nullptr) SDL_GetWindowSize(window.Handle(), &viewportWidth, &viewportHeight);
    keyboardMouse.SetViewport(viewportWidth, viewportHeight);
    const auto requests = keyboardMouse.HandleEvent(event, std::chrono::steady_clock::now());
    const bool targetsWindow = window.Handle() != nullptr && event.key.windowID == SDL_GetWindowID(window.Handle());
    applyRequests(requests, targetsWindow, window);
    if (requests.toggleMouse) {
        setMouseMode(!keyboardMouse.MouseMode());
        mouseModePaused = false;
        showMouseModeStatus();
    }
    if (event.type != SDL_MOUSEMOTION) publish(window.FrameNumber());
}

// Each phone's newest input; a phone that starts pressing takes a player, one silent for
// RemotePad::Gone gives it back. Returns whether any phone's input changed.
void PadInput::updateRemotes() {
    const auto now = std::chrono::steady_clock::now();
    for (std::size_t channel = 0; channel < remotes.size(); ++channel) {
        auto& remote = remotes[channel];
        const auto device = RemotePad::RemoteDevice(channel);
        remote.channel->Greet(now);
        if (auto input = remote.channel->Poll(now)) {
            remote.last = std::move(input);
            remote.seen = now;
            if (remote.last->seat == RemotePad::AssistSeat) {
                // Helps the first player: it gives up a seat it held and takes none.
                if (!remote.helping) {
                    leave(device);
                    remote.helping = true;
                    APS5_LOG_OUT("Pad: phone %zu helps player 1", channel + 1);
                }
                remote.channel->SetPlayer(1);
                answer(remote, 0);
            } else {
                if (remote.helping) {
                    remote.helping = false;
                    APS5_LOG_OUT("Pad: phone %zu no longer helps player 1", channel + 1);
                }
                const bool seated = seats.Of(device) >= 0;
                const int player = seats.Seat(device, RemotePad::Wants(remote.last->state), remote.last->seat);
                if (!seated && player >= 0) APS5_LOG_OUT("Pad: phone %zu is player %d", channel + 1, player + 1);
                remote.channel->SetPlayer(static_cast<std::uint8_t>(player + 1));
                answer(remote, player);
            }
        }
        if (const auto flags = remote.channel->TakeAssist()) setControllersHelp((*flags & RemotePad::AssistControllers) != 0);
        for (const auto& text : remote.channel->TakeTexts()) type(text);
        for (const auto& press : remote.channel->TakePresses()) {
            playerOnePresses.Add(press, now);
            APS5_LOG_OUT("Pad: channel %zu presses 0x%x on player 1 for %lld ms", channel + 1, press.buttons, static_cast<long long>(press.hold.count()));
        }
        if (remote.last && now - remote.seen >= RemotePad::Gone) {
            remote.last.reset();
            remote.helping = false;
            leave(device);
            remote.channel->SetPlayer(0);
        }
        remote.state = RemotePad::Current(remote.last, remote.seen, now);
        remote.aimed = aimed(remote.aim, remote.aimedAt, remote.state);
    }
}

// What the game asks for goes to the launcher at once and again every second while it is open,
// so a launcher that starts again or a phone that joins late still sees it.
void PadInput::updatePrompt(std::chrono::steady_clock::time_point now) {
    if (remotes.empty()) return;
    const auto revision = ImeHostPromptRevision_nid_postfix();
    const bool changed = revision != promptRevision;
    if (!changed && (prompt.id == 0 || now - promptSent < std::chrono::seconds(1))) return;
    if (changed) {
        auto asked = std::make_unique<ImeHostPrompt>();
        promptRevision = ImeGetHostPrompt_nid_postfix(asked.get());
        prompt = RemotePad::Prompt{};
        if (asked->id != 0) {
            prompt.id = asked->id;
            prompt.kind = asked->kind == 2 ? RemotePad::Prompt::Kind::Dialog : RemotePad::Prompt::Kind::Keyboard;
            prompt.type = static_cast<std::uint8_t>(std::min<std::uint32_t>(asked->type, 255));
            prompt.enterLabel = static_cast<std::uint8_t>(std::min<std::uint32_t>(asked->enterLabel, 255));
            prompt.multiline = asked->multiline;
            prompt.maxLength = static_cast<std::uint16_t>(std::min<std::uint32_t>(asked->maxLength, 0xffff));
            prompt.title = RemotePad::Utf8(asked->title);
            prompt.placeholder = RemotePad::Utf8(asked->placeholder);
            prompt.text = RemotePad::Utf8(asked->text);
            APS5_LOG_OUT("Pad: the game asks for text (prompt %u), told to the launcher", prompt.id);
        }
    }
    promptSent = now;
    for (auto& remote : remotes) remote.channel->SendPrompt(prompt);
}

// A phone's text for the prompt open now replaces the game's text: Clear, the text in pieces
// that each fit an ImeHostInput, then Enter or Escape.
void PadInput::type(const RemotePad::TypedText& text) {
    if (prompt.id == 0 || text.prompt != prompt.id) return;
    ImeHostInput clear{};
    clear.kind = ImeHostInputKind::Clear;
    ImePublishInput_nid_postfix(clear);
    for (const auto& piece : RemotePad::TextPieces(text.text, sizeof(ImeHostInput{}.text) - 1)) {
        ImeHostInput input{};
        input.kind = ImeHostInputKind::Text;
        std::memcpy(input.text, piece.data(), piece.size());
        ImePublishInput_nid_postfix(input);
    }
    if (text.action == RemotePad::TypedText::Action::Update) return;
    ImeHostInput finish{};
    finish.kind = text.action == RemotePad::TypedText::Action::Submit ? ImeHostInputKind::Enter : ImeHostInputKind::Escape;
    ImePublishInput_nid_postfix(finish);
    APS5_LOG_OUT("Pad: a phone %s the text for prompt %u", text.action == RemotePad::TypedText::Action::Submit ? "entered" : "cancelled", prompt.id);
}

void PadInput::dispatchPadChords(DisplayWindow& window) {
    const auto requests = keyboardMouse.PadChordRequests(firstPlayerControllerButtons());
    if (ImeCapturesPad_nid_postfix() || ModalDialogCapturesInput_nid_postfix()) return;
    const bool focused = window.Handle() != nullptr && SDL_GetKeyboardFocus() == window.Handle();
    applyRequests(requests, focused, window);
}

void PadInput::applyRequests(const Pad::InputRequests& requests, bool windowFocused, DisplayWindow& window) {
    if (requests.reloadInputMapping) reloadInputMapping();
    if (requests.toggleFullscreen && windowFocused) window.ToggleFullscreen();
    if (requests.toggleBorderless && windowFocused) window.ToggleBorderless();
    if (requests.togglePerformanceOverlay && windowFocused) AgcDriverTogglePerformanceOverlay_nid_postfix();
    if (requests.screenshot && windowFocused) AgcDriverRequestScreenshot_nid_postfix();
    if (requests.showPadStatus && windowFocused) {
        AgcDriverPadStatusShow_nid_postfix();
        reportStatus();
    }
    if (windowFocused) {
        HostVolume volume;
        if (ApplyHostVolumeRequests(requests, &volume)) APS5_LOG_ERR("%s", HostVolumeMessage(volume).c_str());
    }
}

void PadInput::Update(const DisplayWindow& window) {
    const bool mappingChanged = applyMappingSnapshot();
    if (!hostFocusSynced && window.Handle() != nullptr) {
        hostFocusSynced = true;
        HostVolume volume;
        if (HostVolumeFocus_nid_no_patch(SDL_GetKeyboardFocus() == window.Handle(), &volume)) APS5_LOG_ERR("%s", HostVolumeMessage(volume).c_str());
    }
    if (!controllers.empty()) SDL_GameControllerUpdate();
    for (auto& controller : controllers) pollStatus(controller);
    updatePort0();
    reportStatus();
    applyOutput();
    updatePrompt(std::chrono::steady_clock::now());
    std::vector<PadInputState> remotesBefore;
    for (const auto& remote : remotes) remotesBefore.push_back(remote.state);
    updateRemotes();
    for (std::size_t channel = 0; channel < remotes.size(); ++channel) {
        const auto& before = remotesBefore[channel];
        const auto& now = remotes[channel].state;
        if (now.buttons != before.buttons || now.sticks != before.sticks || now.analogButtonsL2 != before.analogButtonsL2 ||
            now.analogButtonsR2 != before.analogButtonsR2 || now.touch != before.touch || now.hasMotion) {
            publish(window.FrameNumber());
            break;
        }
    }
    if (const auto buttons = playerOnePresses.Buttons(std::chrono::steady_clock::now()); buttons != playerOnePressed) {
        playerOnePressed = buttons;
        publish(window.FrameNumber());
    }
    sampleControllers();
    if (keyboardMouse.MouseMode() || mouseModePaused) {
        auto* const focused = SDL_GetKeyboardFocus();
        if (keyboardMouse.MouseMode() && focused == nullptr) {
            keyboardMouse.Release();
            pauseMouseMode();
            publish(window.FrameNumber());
            return;
        }
        if (mouseModePaused && focused != nullptr && focused == window.Handle()) {
            mouseModePaused = false;
            showMouseModeStatus();
        }
    }
    const bool changed = keyboardMouse.Advance(std::chrono::steady_clock::now());
    const bool captured = ImeCapturesPad_nid_postfix() || ModalDialogCapturesInput_nid_postfix();
    const bool captureChanged = std::exchange(padCaptured, captured) != captured;
    if (!controllers.empty() || keyboardMouse.MouseMode() || changed || captured || captureChanged || mappingChanged) {
        publish(window.FrameNumber());
    }
}

// While the on-screen keyboard (ImeCapturesPad) or a system dialog (ModalDialogCapturesInput) reads
// the pad, the game sees a neutral pad; buttons held through the capture stay released for the game
// until they are let go.
PadInputState PadInput::handOff(int slot, PadInputState state) {
    auto& held = outputs[static_cast<std::size_t>(slot)].heldThroughCapture;
    const bool imeCaptures = ImeCapturesPad_nid_postfix();
    if (imeCaptures || ModalDialogCapturesInput_nid_postfix()) {
        if (slot == 0) PadApplyInjectedInput_nid_postfix(&state);
        if (slot == 0 && imeCaptures) ImePublishPad_nid_postfix({state.buttons, state.sticks[0], state.sticks[1], state.analogButtonsL2});
        else if (slot == 0) ModalDialogPublishPad_nid_postfix({state.buttons, state.sticks[0], state.sticks[1], state.analogButtonsL2});
        held = state.buttons;
        PadInputState neutral;
        neutral.hasMotion = false;
        neutral.deviceKind = state.deviceKind;
        neutral.intercepted = true;
        return neutral;
    }
    held &= state.buttons;
    state.buttons &= ~held;
    if ((held & static_cast<std::uint32_t>(Pad::PadButton::L2)) != 0) state.analogButtonsL2 = 0;
    if ((held & static_cast<std::uint32_t>(Pad::PadButton::R2)) != 0) state.analogButtonsR2 = 0;
    return state;
}

// Every player's pad from the device seated there; the first player's also from the keyboard,
// the mouse and the launcher's presses, and published even with no device (APS5_PAD_SCRIPT is
// upstream's, injected by libScePad).
void PadInput::publish(std::uint64_t frame) {
    for (int player = 0; player < PAD_MAX_CONTROLLERS; ++player) {
        std::optional<PadInputState> device;
        for (const auto& controller : controllers) {
            if (!controller.helping && seats.Of(static_cast<std::uint32_t>(controller.id)) == player) device = controller.aimed;
        }
        for (std::size_t channel = 0; channel < remotes.size(); ++channel) {
            if (!remotes[channel].helping && seats.Of(RemotePad::RemoteDevice(channel)) == player) device = RemotePad::Merge(device.value_or(PadInputState{}), remotes[channel].aimed);
        }
        if (player == 0) {
            // Assist: every helper's input joins the first player's.
            for (const auto& controller : controllers) {
                if (controller.helping) device = RemotePad::Assisted(device.value_or(PadInputState{}), controller.aimed);
            }
            for (const auto& remote : remotes) {
                if (remote.helping) device = RemotePad::Assisted(device.value_or(PadInputState{}), remote.aimed);
            }
        }
        if (player != 0) {
            if (!device) continue;
            if (!published[static_cast<std::size_t>(player)]) {
                PadSetPortConnected_nid_postfix(player, true);
                UserServiceSetUserConnected_nid_postfix(player, true);
                APS5_LOG_OUT("Pad: player %d joined", player + 1);
            }
            published[static_cast<std::size_t>(player)] = true;
            PadPublishInputForPort_nid_postfix(player, handOff(player, *device));
            continue;
        }
        // ANYPS5_PAD_PORT0_STATE=controller: while the first player's port is withdrawn it reads neutral.
        PadInputState state;
        if (port0.Connected()) {
            state = keyboardMouse.Compose(device.value_or(PadInputState{}));
            state.buttons |= playerOnePressed;
        }
        state = handOff(0, state);
        PadPublishInput_nid_postfix(state);
        if (auto* telemetry = VideoOutTelemetry::Instance(); telemetry != nullptr) VideoOutTelemetry::EmitPadIfChanged(*telemetry, telemetryFilter, frame, state);
    }
}
