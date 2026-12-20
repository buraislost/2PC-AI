#pragma once
#include "CaptureInterface.h"
#include "Config/ConfigTypes.h"
#include <Processing.NDI.Lib.h>
#include <memory>

namespace capture {

    class NDICaptureSource : public CaptureSourceBase {
    public:
        NDICaptureSource(spdlog::logger& logger, std::shared_ptr<FrameSlot> frameSlot);
        ~NDICaptureSource();

        bool Initialize(const config::RemoteConfig& config) override;
        std::string GetSourceName() const override;

    protected:
        bool Connect() override;
        void Disconnect() override;
        bool IsConnected() const override;
        bool ReceiveFrame() override;

    private:
        bool FindSources();

    private:
        NDIlib_recv_instance_t receiver_{nullptr};
        NDIlib_find_instance_t finder_{nullptr};
        std::string selectedSourceName_;
        std::atomic<bool> isConnected_{false};
        uint32_t frameCounter_{0};
    };
} // namespace capture
