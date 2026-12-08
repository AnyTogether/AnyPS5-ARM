#ifndef CORE_LIBS_PRX_LIBSCEVIDEOOUT_PADINPUT_HPP
#define CORE_LIBS_PRX_LIBSCEVIDEOOUT_PADINPUT_HPP

#include "SDL_events.h"
#include "SDL_gamecontroller.h"
#include "SDL_hidapi.h"
#include "prx/libScePad/include/InputMapping.hpp"
#include "prx/libScePad/include/KeyboardMouse.hpp"
#include "prx/libScePad/include/PadState.hpp"
#include "prx/libScePad/include/Pad.hpp"
#include "prx/libScePad/include/PadIdentify.hpp"
#include "prx/libScePad/include/ControllerAssignment.hpp"
#include "prx/libSceVideoOut/include/PadOutputPacing.hpp"
#include "prx/libSceVideoOut/include/GyroAim.hpp"
#include "prx/libSceVideoOut/include/RemotePad.hpp"
#include "prx/libSceVideoOut/include/Port0Presence.hpp"
#include "prx/libSceAgcDriver/Execution/include/PadStatus.hpp"
#include <array>
#include <atomic>
#include <chrono>
#include <memory>
#include <optional>
#include <string>
#include <thread>
#include <vector>
#include "prx/libSceVideoOut/include/Telemetry.hpp"

class DisplayWindow;

// The players' pads, fed by the keyboard and mouse, the Mac's game controllers and the phones the
// launcher brings. A controller or phone becomes a player the first time it is used (RemotePad::Seats);
// the keyboard and mouse always drive the first player. A press the launcher sends (RemotePad::Press)
// holds buttons on the first player's pad, whoever drives it, and takes no seat. A device the
// launcher marks as helping (assist) adds its input to the first player's and takes no seat either.
class PadInput {
public:
    PadInput();
    ~PadInput();
    PadInput(const PadInput&) = delete;
    PadInput& operator=(const PadInput&) = delete;
    void HandleEvent(const SDL_Event& event, DisplayWindow& window);
    void Update(const DisplayWindow& window);
    bool MouseModeEnabled() const { return keyboardMouse.MouseMode(); }
    bool SlotOccupied(int slot) const { return seats.Held(slot); }

private:
    struct Controller {
        SDL_GameController* handle = nullptr;
        SDL_JoystickID id = -1;
        PadInputState state{};
        bool outputPending = true;
        bool sensors = true;
        // Upstream's: the motors were last started (cleared when rumble pauses on focus loss).
        bool rumbleLive = false;
        std::chrono::steady_clock::time_point nextRumbleRefresh{};
        LightBarPacer lightBar;
        TriggerEffectCache triggerEffect;
        // Helps the first player (assist) rather than holding a seat.
        bool helping = false;
        // What the game reads: the state with gyro aiming's turn on the right stick.
        PadInputState aimed{};
        std::optional<GyroAim::Aim> aim;
        std::chrono::steady_clock::time_point aimedAt{};
        // The DualSense trigger state report (upstream), published to the controller's player's port.
        SDL_hid_device* statusHid = nullptr;
        // Whether the Bluetooth haptics stream was tried on it as the first player's controller.
        bool hapticsTried = false;
        // ANYPS5_PAD_IDENTIFY's pulse, and what the pad status panel shows for it.
        Pad::IdentifyScheduler identify;
        AgcDriver::PadKind kind = AgcDriver::PadKind::Unknown;
        std::string name;
        // Its SDL serial, and the player its serial is configured for (ANYPS5_PAD_PLAYER_<n>_SERIAL), or -1.
        std::string serial;
        int reserved = -1;
    };
    struct Remote {
        std::unique_ptr<RemotePad::Channel> channel;
        std::optional<RemotePad::Input> last;
        std::chrono::steady_clock::time_point seen{};
        PadInputState state{};
        // The launcher marks it as helping the first player (byte 13 = AssistSeat).
        bool helping = false;
        PadInputState aimed{};
        std::optional<GyroAim::Aim> aim;
        std::chrono::steady_clock::time_point aimedAt{};
    };
    struct Output {
        std::uint32_t sequence = 0;
        PadOutputState state{};
        std::uint32_t heldThroughCapture = 0;
    };

    explicit PadInput(Pad::InputConfiguration configuration);
    void publish(std::uint64_t frame);
    bool applyMappingSnapshot();
    void reloadInputMapping();
    void dispatchPadChords(DisplayWindow& window);
    void applyRequests(const Pad::InputRequests& requests, bool windowFocused, DisplayWindow& window);
    void startInputMappingWatch();
    void watchInputMapping(std::string titleId, Pad::InputMappingWatch watch);
    std::uint32_t firstPlayerControllerButtons() const;
    void setMouseMode(bool enabled);
    void pauseMouseMode();
    void showMouseModeStatus() const;
    void openAvailableControllers();
    void openController(int deviceIndex);
    void closeController(SDL_JoystickID id);
    void sampleControllers();
    PadInputState sampleController(SDL_GameController* controller) const;
    PadInputState handOff(int slot, PadInputState state);
    void applyOutput();
    void applyOutput(Controller& controller, const PadOutputState& output, int player);
    void enableSensors(Controller& controller, bool wanted);
    void updateRemotes();
    void answer(Remote& remote, int player);
    void leave(std::uint32_t device);
    void updatePrompt(std::chrono::steady_clock::time_point now);
    void setControllersHelp(bool help);
    PadInputState aimed(std::optional<GyroAim::Aim>& aim, std::chrono::steady_clock::time_point& at, const PadInputState& state);
    bool sensorsWanted(bool motionEnabled) const { return motionEnabled || gyro.has_value(); }
    int playerOf(const Controller& controller) const;
    void type(const RemotePad::TypedText& text);
    void identify(Controller& controller, int player);
    void openStatus(Controller& controller);
    void pollStatus(Controller& controller);
    void closeStatus(Controller& controller);
    AgcDriver::PadStatusSnapshot statusSnapshot() const;
    void reportStatus();
    bool port0Bound() const;
    void updatePort0();
    void applyPort0(bool connected);
    void openHaptics(SDL_GameController* controller);
    void closeHaptics();
    void streamHaptics();

    Pad::InputMappingStore mappings;
    std::shared_ptr<const Pad::InputConfiguration> appliedMapping;
    Pad::KeyboardMouse keyboardMouse;
    Pad::IdentifyMode identifyMode = Pad::IdentifyMode::Off;
    Pad::ControllerAssignment controllerAssignment = Pad::ControllerAssignment::FromEnvironment();
    std::vector<Controller> controllers;
    std::vector<Remote> remotes;
    RemotePad::Seats seats;
    RemotePad::Presses playerOnePresses;
    std::uint32_t playerOnePressed = 0;
    std::array<Output, PAD_MAX_CONTROLLERS> outputs{};
    std::array<bool, PAD_MAX_CONTROLLERS> published{};
    // The text the game asks for, as the launcher was last told it (RemotePad prompt).
    RemotePad::Prompt prompt;
    std::uint32_t promptRevision = 0;
    std::chrono::steady_clock::time_point promptSent{};
    // The launcher's assist flags (RemotePad::AssistControllers).
    bool controllersHelp = false;
    // Gyro aiming for every device (ANYPS5_GYRO_AIM), nil while off.
    std::optional<GyroAim::Settings> gyro;
    VideoOutTelemetry::PadChangeFilter telemetryFilter;
    AgcDriver::PadStatusProvider statusProvider;
    Port0Presence::Mode port0Mode;
    Port0Presence::Presence port0;
    bool padCaptured = false;
    bool controllerSubsystem = false;
    bool mouseModePaused = false;
    bool hostFocusSynced = false;
    // Bluetooth DualSense haptics (upstream's slot 0): the first player's controller.
    SDL_hid_device* haptics = nullptr;
    SDL_JoystickID hapticsController = -1;
    std::atomic<bool> hapticsRunning{false};
    std::thread hapticsThread;
    bool hapticsRumbled = false;
    std::atomic<std::chrono::steady_clock::rep> hapticsReconfigureAt{0};
    std::thread mappingWatchThread;
    std::atomic<bool> mappingWatchStop{false};
};

#endif
