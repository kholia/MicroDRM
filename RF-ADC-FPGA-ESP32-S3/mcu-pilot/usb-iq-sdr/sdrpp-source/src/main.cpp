#include <RtAudio.h>
#include <config.h>
#include <core.h>
#include <gui/smgui.h>
#include <module.h>
#include <signal_path/signal_path.h>
#include <utils/flog.h>
#include <utils/optionlist.h>

#include <atomic>
#include <cmath>
#include <cstring>
#include <memory>
#include <string>

#include "dream_cdc_control.h"

#define CONCAT(a, b) ((std::string(a) + b).c_str())

SDRPP_MOD_INFO{
    /* Name:         */ "dream_baby_sdr_source",
    /* Description:  */ "Native tunable source for the Dream Baby SDR",
    /* Author:       */ "Dream Baby SDR project",
    /* Version:      */ 0, 2, 0,
    /* Max instances */ 1
};

ConfigManager config;

namespace {
constexpr double kSampleRate = 48000.0;
constexpr uint32_t kDefaultFrequency = 789000;
constexpr uint32_t kMinimumFrequency = 1000;
constexpr uint32_t kMaximumFrequency = 14999000;

struct DeviceInfo {
    RtAudio::DeviceInfo info;
    unsigned int id = 0;
    bool operator==(const DeviceInfo& other) const { return id == other.id; }
};

bool looksLikeDream(const std::string& name) {
    return name.find("Dream") != std::string::npos ||
           name.find("DREAM") != std::string::npos;
}
}  // namespace

class DreamBabySdrSource : public ModuleManager::Instance {
public:
    explicit DreamBabySdrSource(std::string instanceName)
        : name_(std::move(instanceName)) {
#if RTAUDIO_VERSION_MAJOR >= 6
        audio_.setErrorCallback(&errorCallback);
#endif
        handler_.ctx = this;
        handler_.selectHandler = menuSelected;
        handler_.deselectHandler = menuDeselected;
        handler_.menuHandler = menuHandler;
        handler_.startHandler = start;
        handler_.stopHandler = stop;
        handler_.tuneHandler = tune;
        handler_.stream = &stream_;

        config.acquire();
        const std::string savedDevice = config.conf["device"];
        const std::string cdcPath = config.conf["cdcPath"];
        config.release();
        control_ = std::make_unique<DreamCdcControl>(cdcPath);

        refreshDevices();
        selectDevice(savedDevice);
        sigpath::sourceManager.registerSource("Dream Baby SDR", &handler_);
    }

    ~DreamBabySdrSource() override {
        stop(this);
        control_->stop();
        sigpath::sourceManager.unregisterSource("Dream Baby SDR");
    }

    void postInit() override {}
    void enable() override { enabled_ = true; }
    void disable() override { enabled_ = false; }
    bool isEnabled() override { return enabled_; }

private:
    void refreshDevices() {
        devices_.clear();
#if RTAUDIO_VERSION_MAJOR >= 6
        for (const unsigned int id : audio_.getDeviceIds()) {
#else
        for (unsigned int id = 0; id < audio_.getDeviceCount(); ++id) {
#endif
            try {
                auto info = audio_.getDeviceInfo(id);
#if !defined(RTAUDIO_VERSION_MAJOR) || RTAUDIO_VERSION_MAJOR < 6
                if (!info.probed) continue;
#endif
                if (info.inputChannels < 2) continue;
                devices_.define(info.name, info.name, DeviceInfo{info, id});
            } catch (const std::exception& error) {
                flog::warn("Dream Baby SDR: cannot inspect audio device {}: {}",
                           id, error.what());
            }
        }
    }

    void selectDevice(const std::string& requested) {
        if (devices_.empty()) {
            selectedDevice_.clear();
            deviceId_ = 0;
            return;
        }
        std::string selection = requested;
        if (!devices_.keyExists(selection)) {
            selection.clear();
            for (int i = 0; i < devices_.size(); ++i) {
                if (looksLikeDream(devices_.key(i))) {
                    selection = devices_.key(i);
                    break;
                }
            }
        }
        if (selection.empty() || !devices_.keyExists(selection)) {
            selectedDevice_.clear();
            deviceId_ = 0;
            return;
        }
        deviceId_ = devices_.keyId(selection);
        selectedDevice_ = selection;
    }

    void sendCurrentFrequency() {
        const auto rounded = static_cast<uint64_t>(std::llround(frequency_));
        if (rounded < kMinimumFrequency || rounded > kMaximumFrequency) {
            flog::error("Dream Baby SDR: frequency {} Hz is outside {}..{} Hz",
                        rounded, kMinimumFrequency, kMaximumFrequency);
            return;
        }
        control_->requestFrequency(static_cast<uint32_t>(rounded));
    }

    static void menuSelected(void* context) {
        auto* self = static_cast<DreamBabySdrSource*>(context);
        core::setInputSampleRate(kSampleRate);
        self->control_->start();
        core::configManager.acquire();
        self->frequency_ = core::configManager.conf["frequency"];
        core::configManager.release();
        self->sendCurrentFrequency();
        flog::info("Dream Baby SDR source selected at {} Hz", self->frequency_);
    }

    static void menuDeselected(void* context) {
        auto* self = static_cast<DreamBabySdrSource*>(context);
        self->control_->stop();
        flog::info("Dream Baby SDR source deselected");
    }

    static void start(void* context) {
        auto* self = static_cast<DreamBabySdrSource*>(context);
        if (self->running_) return;
        if (self->selectedDevice_.empty()) {
            flog::error("Dream Baby SDR audio interface was not found");
            return;
        }

        self->control_->start();
        self->sendCurrentFrequency();
        RtAudio::StreamParameters input;
        input.deviceId = self->devices_[self->deviceId_].id;
        input.nChannels = 2;
        input.firstChannel = 0;
        unsigned int frames = 240;
        RtAudio::StreamOptions options;
        options.flags = RTAUDIO_MINIMIZE_LATENCY;
        options.streamName = "Dream Baby SDR IQ";

        try {
            self->audio_.openStream(nullptr, &input, RTAUDIO_FLOAT32,
                                    static_cast<unsigned int>(kSampleRate),
                                    &frames, audioCallback, self, &options);
            self->audio_.startStream();
            self->running_ = true;
            flog::info("Dream Baby SDR started: device='{}' rate={} frames={}",
                       self->selectedDevice_, kSampleRate, frames);
        } catch (const std::exception& error) {
            flog::error("Dream Baby SDR could not open '{}': {}",
                        self->selectedDevice_, error.what());
            if (self->audio_.isStreamOpen()) self->audio_.closeStream();
        }
    }

    static void stop(void* context) {
        auto* self = static_cast<DreamBabySdrSource*>(context);
        if (!self->running_) return;
        self->running_ = false;
        self->stream_.stopWriter();
        try {
            if (self->audio_.isStreamRunning()) self->audio_.stopStream();
            if (self->audio_.isStreamOpen()) self->audio_.closeStream();
        } catch (const std::exception& error) {
            flog::warn("Dream Baby SDR stop warning: {}", error.what());
        }
        self->stream_.clearWriteStop();
        flog::info("Dream Baby SDR stopped");
    }

    static void tune(double frequency, void* context) {
        auto* self = static_cast<DreamBabySdrSource*>(context);
        /* SDR++ invokes the selected source once with its pre-init 0-Hz
           placeholder. Do not overwrite the last useful center with it. */
        if (frequency < kMinimumFrequency) return;
        self->frequency_ = frequency;
        self->sendCurrentFrequency();
        flog::info("Dream Baby SDR tune: {} Hz", frequency);
    }

    static void menuHandler(void* context) {
        auto* self = static_cast<DreamBabySdrSource*>(context);
        if (self->running_) SmGui::BeginDisabled();

        SmGui::FillWidth();
        SmGui::ForceSync();
        if (!self->devices_.empty() &&
            SmGui::Combo(CONCAT("##_dream_device_", self->name_),
                         &self->deviceId_, self->devices_.txt)) {
            self->selectDevice(self->devices_.key(self->deviceId_));
            config.acquire();
            config.conf["device"] = self->selectedDevice_;
            config.release(true);
        }
        SmGui::SameLine();
        SmGui::FillWidth();
        SmGui::ForceSync();
        if (SmGui::Button(CONCAT("Refresh##_dream_refresh_", self->name_))) {
            const std::string previous = self->selectedDevice_;
            self->refreshDevices();
            self->selectDevice(previous);
            self->control_->reconnect();
        }
        if (self->running_) SmGui::EndDisabled();

        const auto state = self->control_->snapshot();
        SmGui::LeftLabel("Sample rate");
        SmGui::Text("48.0 kHz complex IQ");
        SmGui::LeftLabel("Useful panorama");
        SmGui::Text("22.4 kHz (use Normal tuning)");
        SmGui::LeftLabel("Control");
        ImGui::Text("%s", state.connected ? "Connected" : "Searching");
        SmGui::LeftLabel("CDC");
        ImGui::Text("%s", state.path.empty() ? "auto" : state.path.c_str());
        SmGui::LeftLabel("Tuned");
        ImGui::Text("%.3f kHz", state.requestedFrequency / 1000.0);
        SmGui::LeftLabel("Commands");
        ImGui::Text("%llu sent, %llu ack, %llu errors",
                    static_cast<unsigned long long>(state.commandsSent),
                    static_cast<unsigned long long>(state.acknowledgements),
                    static_cast<unsigned long long>(state.errors));
        SmGui::LeftLabel("IQ overflows");
        ImGui::Text("%llu", static_cast<unsigned long long>(
                                 self->inputOverflows_.load()));
        if (!state.lastLine.empty()) {
            SmGui::LeftLabel("Device");
            ImGui::Text("%s", state.lastLine.c_str());
        }
    }

    static int audioCallback(void*, void* inputBuffer,
                             unsigned int frameCount, double,
                             RtAudioStreamStatus status, void* context) {
        auto* self = static_cast<DreamBabySdrSource*>(context);
        if (status & RTAUDIO_INPUT_OVERFLOW) ++self->inputOverflows_;
        if (!inputBuffer) return 0;
        std::memcpy(self->stream_.writeBuf, inputBuffer,
                    frameCount * sizeof(dsp::complex_t));
        return self->stream_.swap(frameCount) ? 0 : 1;
    }

#if RTAUDIO_VERSION_MAJOR >= 6
    static void errorCallback(RtAudioErrorType type,
                              const std::string& message) {
        if (type != RtAudioErrorType::RTAUDIO_NO_ERROR)
            flog::warn("Dream Baby SDR audio: {} ({})", message,
                       static_cast<int>(type));
    }
#endif

    std::string name_;
    bool enabled_ = true;
    bool running_ = false;
    double frequency_ = kDefaultFrequency;
    SourceManager::SourceHandler handler_{};
    dsp::stream<dsp::complex_t> stream_;
    RtAudio audio_;
    OptionList<std::string, DeviceInfo> devices_;
    std::string selectedDevice_;
    int deviceId_ = 0;
    std::unique_ptr<DreamCdcControl> control_;
    std::atomic<uint64_t> inputOverflows_{0};
};

MOD_EXPORT void _INIT_() {
    json defaults = json::object();
    defaults["device"] = "";
    defaults["cdcPath"] = "";
    config.setPath(core::args["root"].s() +
                   "/dream_baby_sdr_source_config.json");
    config.load(defaults);
    config.enableAutoSave();
}

MOD_EXPORT ModuleManager::Instance* _CREATE_INSTANCE_(std::string name) {
    return new DreamBabySdrSource(std::move(name));
}

MOD_EXPORT void _DELETE_INSTANCE_(ModuleManager::Instance* instance) {
    delete static_cast<DreamBabySdrSource*>(instance);
}

MOD_EXPORT void _END_() {
    config.disableAutoSave();
    config.save();
}
