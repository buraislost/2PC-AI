#pragma once
#include "CaptureInterface.h"
#include "JpegDecoder.h"
#include "Config/ConfigTypes.h"
#include <memory>
#include <string>
#include <atomic>
#include <thread>
#include <map>
#include <mutex>

#ifdef _WIN32
#include <winsock2.h>
#include <ws2tcpip.h>
#else
#include <sys/socket.h>
#include <netinet/in.h>
#include <arpa/inet.h>
#endif

namespace capture {

class TeleportCaptureSource : public CaptureSourceBase {
public:
    TeleportCaptureSource(spdlog::logger& logger, std::shared_ptr<FrameSlot> frameSlot);
    ~TeleportCaptureSource();

    bool Initialize(const config::RemoteConfig& config) override;
    std::string GetSourceName() const override;

protected:
    bool Connect() override;
    void Disconnect() override;
    bool IsConnected() const override;
    bool ReceiveFrame() override;

private:
    // obs-teleport packet structures
    #pragma pack(push, 1)
    struct PacketHeader {
        char type[4];
        uint64_t timestamp;
        int32_t size;
    };

    struct ImageHeader {
        float color_matrix[16];
        float color_range_min[3];
        float color_range_max[3];
    };

    struct WaveHeader {
        int32_t format;
        int32_t sample_rate;
        int32_t speakers;
        int32_t frames;
    };
    #pragma pack(pop)

    struct TeleportService {
        std::string name;
        std::string address;
        int port;
        std::chrono::steady_clock::time_point lastSeen;
    };

    void DiscoveryThread();
    bool ReadExact(void* buffer, size_t size);

private:
#ifdef _WIN32
    SOCKET tcpSocket_{INVALID_SOCKET};
    SOCKET discoverySocket_{INVALID_SOCKET};
#else
    int tcpSocket_{-1};
    int discoverySocket_{-1};
#endif
    std::atomic<bool> isConnected_{false};
    std::string targetAddress_;
    int targetPort_{0};

    // Discovery
    std::map<std::string, TeleportService> discoveredServices_;
    std::thread discoveryThread_;
    std::atomic<bool> discoveryRunning_{false};
    std::mutex discoveryMutex_;

    // Shared JPEG decoder
    JpegDecoder jpegDecoder_;

    // JPEG receive buffer
    std::unique_ptr<uint8_t[]> jpegBuffer_;
    size_t jpegBufferSize_{0};

    // Constants
    static constexpr int MAX_JPEG_SIZE = 10 * 1024 * 1024;
    static constexpr int DISCOVERY_PORT = 9999;
    static constexpr size_t MAX_DISCOVERED_SERVICES = 32;
    static constexpr char MULTICAST_ADDRESS[] = "239.255.255.250";
};

} // namespace capture