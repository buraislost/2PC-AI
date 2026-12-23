#include "TeleportCaptureSource.h"
#include <algorithm>

#ifdef _WIN32
#pragma comment(lib, "ws2_32.lib")
#endif

namespace capture {

TeleportCaptureSource::TeleportCaptureSource(spdlog::logger& logger, std::shared_ptr<FrameSlot> frameSlot)
    : CaptureSourceBase(logger, frameSlot)
{
#ifdef _WIN32
    WSADATA wsaData;
    WSAStartup(MAKEWORD(2, 2), &wsaData);
#endif
}

TeleportCaptureSource::~TeleportCaptureSource()
{
    Stop();
    Disconnect();

    discoveryRunning_ = false;
    if (discoveryThread_.joinable()) {
        discoveryThread_.join();
    }

    // The discovery thread owns this socket until it has been joined
#ifdef _WIN32
    if (discoverySocket_ != INVALID_SOCKET) {
        closesocket(discoverySocket_);
        discoverySocket_ = INVALID_SOCKET;
    }
    WSACleanup();
#else
    if (discoverySocket_ >= 0) {
        close(discoverySocket_);
        discoverySocket_ = -1;
    }
#endif
}

bool TeleportCaptureSource::Initialize(const config::RemoteConfig& config)
{
    config_ = config;

    // Use base class buffer allocation
    int targetSize = config.capture.size;
    AllocateFrameBuffer(targetSize, targetSize);

    // Crop offsets from config
    cropOffsetX_ = config_.capture.teleport.offset_x;
    cropOffsetY_ = config_.capture.teleport.offset_y;

    // Validate JPEG decoder
    if (!jpegDecoder_.IsValid()) {
        logger_.error("Failed to initialize JPEG decoder");
        return false;
    }

    // Start discovery
    discoveryRunning_ = true;
    discoveryThread_ = std::thread(&TeleportCaptureSource::DiscoveryThread, this);

    logger_.info("TeleportCaptureSource initialized: {}x{}, crop offset ({},{})",
                 frameWidth_, frameHeight_, cropOffsetX_, cropOffsetY_);
    return true;
}

std::string TeleportCaptureSource::GetSourceName() const
{
    return "Teleport";
}

bool TeleportCaptureSource::Connect()
{
    if (isConnected_) {
        return true;
    }

    // Check if we discovered a service
    TeleportService service;
    {
        std::lock_guard<std::mutex> lock(discoveryMutex_);
        if (discoveredServices_.empty()) {
            return false;
        }
        service = discoveredServices_.begin()->second;
    }

    // Create TCP socket
#ifdef _WIN32
    tcpSocket_ = socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
    if (tcpSocket_ == INVALID_SOCKET) {
        logger_.error("Failed to create TCP socket");
        return false;
    }

    // Set timeout
    DWORD timeout = 5000;
    setsockopt(tcpSocket_, SOL_SOCKET, SO_RCVTIMEO, (const char*)&timeout, sizeof(timeout));
#else
    tcpSocket_ = socket(AF_INET, SOCK_STREAM, 0);
    if (tcpSocket_ < 0) {
        logger_.error("Failed to create TCP socket");
        return false;
    }

    struct timeval tv;
    tv.tv_sec = 5;
    tv.tv_usec = 0;
    setsockopt(tcpSocket_, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof(tv));
#endif

    // Connect
    sockaddr_in addr{};
    addr.sin_family = AF_INET;
    addr.sin_port = htons(service.port);
    inet_pton(AF_INET, service.address.c_str(), &addr.sin_addr);

    if (connect(tcpSocket_, (sockaddr*)&addr, sizeof(addr)) < 0) {
#ifdef _WIN32
        closesocket(tcpSocket_);
        tcpSocket_ = INVALID_SOCKET;
#else
        close(tcpSocket_);
        tcpSocket_ = -1;
#endif
        return false;
    }

    targetAddress_ = service.address;
    targetPort_ = service.port;
    isConnected_ = true;

    logger_.info("Connected to '{}' at {}:{}", service.name, service.address, service.port);
    return true;
}

void TeleportCaptureSource::Disconnect()
{
    isConnected_ = false;

#ifdef _WIN32
    if (tcpSocket_ != INVALID_SOCKET) {
        closesocket(tcpSocket_);
        tcpSocket_ = INVALID_SOCKET;
    }
#else
    if (tcpSocket_ >= 0) {
        close(tcpSocket_);
        tcpSocket_ = -1;
    }
#endif
}

bool TeleportCaptureSource::IsConnected() const
{
    return isConnected_;
}

bool TeleportCaptureSource::ReadExact(void* buffer, size_t size)
{
    size_t totalRead = 0;
    char* ptr = static_cast<char*>(buffer);

    while (totalRead < size) {
#ifdef _WIN32
        int bytesRead = recv(tcpSocket_, ptr + totalRead, size - totalRead, 0);
        if (bytesRead <= 0) {
            return false;
        }
#else
        ssize_t bytesRead = recv(tcpSocket_, ptr + totalRead, size - totalRead, 0);
        if (bytesRead <= 0) {
            return false;
        }
#endif
        totalRead += bytesRead;
    }

    return true;
}

bool TeleportCaptureSource::ReceiveFrame()
{
    if (!isConnected_) {
        return false;
    }

    // Read packet header
    PacketHeader header;
    if (!ReadExact(&header, sizeof(header))) {
        Disconnect();
        return false;
    }

    std::string type(header.type, 4);

    if (type == "JPEG") {
        // Read image header
        ImageHeader imgHeader;
        if (!ReadExact(&imgHeader, sizeof(imgHeader))) {
            Disconnect();
            return false;
        }

        // Validate size
        if (header.size <= 0 || header.size > MAX_JPEG_SIZE) {
            Disconnect();
            return false;
        }

        // Resize JPEG buffer if needed
        if (jpegBufferSize_ < static_cast<size_t>(header.size)) {
            jpegBufferSize_ = header.size;
            jpegBuffer_ = std::make_unique<uint8_t[]>(jpegBufferSize_);
        }

        // Read JPEG data
        if (!ReadExact(jpegBuffer_.get(), header.size)) {
            Disconnect();
            return false;
        }

        // Use shared JpegDecoder with crop
        if (!jpegDecoder_.DecodeAndCrop(jpegBuffer_.get(), header.size, rgbBuffer_.get(),
                                        frameWidth_, frameHeight_, cropOffsetX_, cropOffsetY_)) {
            return false;
        }

        metrics_.bytesReceived += header.size;
        return true;
    }
    else if (type == "WAVE") {
        // Skip audio
        WaveHeader waveHeader;
        if (!ReadExact(&waveHeader, sizeof(waveHeader))) {
            Disconnect();
            return false;
        }

        if (header.size > 0 && header.size < MAX_JPEG_SIZE) {
            std::vector<uint8_t> audioBuffer(header.size);
            ReadExact(audioBuffer.data(), header.size);
        }
        return false;
    }
    else {
        Disconnect();
        return false;
    }
}

void TeleportCaptureSource::DiscoveryThread()
{
    // Optional sender filter: only accept announcements from this address
    const std::string& host = config_.capture.teleport.host;
    in_addr allowedAddr{};
    if (!host.empty() && inet_pton(AF_INET, host.c_str(), &allowedAddr) != 1) {
        logger_.error("Teleport host '{}' is not an IPv4 address, discovery not started", host);
        return;
    }

    logger_.info("Discovery started: {}:{}", MULTICAST_ADDRESS, DISCOVERY_PORT);

    // Create UDP socket
#ifdef _WIN32
    discoverySocket_ = socket(AF_INET, SOCK_DGRAM, IPPROTO_UDP);
    if (discoverySocket_ == INVALID_SOCKET) {
        return;
    }
#else
    discoverySocket_ = socket(AF_INET, SOCK_DGRAM, 0);
    if (discoverySocket_ < 0) {
        return;
    }
#endif

    // Set SO_REUSEADDR
    int reuse = 1;
    setsockopt(discoverySocket_, SOL_SOCKET, SO_REUSEADDR, (const char*)&reuse, sizeof(reuse));

    // Bind to multicast port
    sockaddr_in localAddr{};
    localAddr.sin_family = AF_INET;
    localAddr.sin_port = htons(DISCOVERY_PORT);
    localAddr.sin_addr.s_addr = INADDR_ANY;

    if (bind(discoverySocket_, (sockaddr*)&localAddr, sizeof(localAddr)) < 0) {
#ifdef _WIN32
        closesocket(discoverySocket_);
        discoverySocket_ = INVALID_SOCKET;
#else
        close(discoverySocket_);
        discoverySocket_ = -1;
#endif
        return;
    }

    // Join multicast group
    struct ip_mreq mreq{};
    inet_pton(AF_INET, MULTICAST_ADDRESS, &mreq.imr_multiaddr);
    mreq.imr_interface.s_addr = INADDR_ANY;

    if (setsockopt(discoverySocket_, IPPROTO_IP, IP_ADD_MEMBERSHIP, (const char*)&mreq, sizeof(mreq)) < 0) {
#ifdef _WIN32
        closesocket(discoverySocket_);
        discoverySocket_ = INVALID_SOCKET;
#else
        close(discoverySocket_);
        discoverySocket_ = -1;
#endif
        return;
    }

    // Set timeout (also bounds how long the destructor waits for this thread)
#ifdef _WIN32
    DWORD ms = 500;
    setsockopt(discoverySocket_, SOL_SOCKET, SO_RCVTIMEO, (const char*)&ms, sizeof(ms));
#else
    struct timeval tv;
    tv.tv_sec = 0;
    tv.tv_usec = 500000;
    setsockopt(discoverySocket_, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof(tv));
#endif

    // Listen for announcements
    char buffer[2048];
    sockaddr_in senderAddr{};

    while (discoveryRunning_) {
        socklen_t senderAddrLen = sizeof(senderAddr);
        int bytesReceived = recvfrom(discoverySocket_, buffer, sizeof(buffer) - 1, 0,
                                     (sockaddr*)&senderAddr, &senderAddrLen);

        const bool senderAllowed = host.empty() || senderAddr.sin_addr.s_addr == allowedAddr.s_addr;
        if (bytesReceived > 0 && senderAllowed) {
            buffer[bytesReceived] = '\0';
            std::string payload(buffer, bytesReceived);

            // Parse JSON: {"Name":"...","Port":1234,...}
            std::string name;
            int port = 0;

            size_t namePos = payload.find("\"Name\":\"");
            if (namePos != std::string::npos) {
                namePos += 8;
                size_t nameEnd = payload.find("\"", namePos);
                if (nameEnd != std::string::npos) {
                    name = payload.substr(namePos, nameEnd - namePos);
                }
            }

            size_t portPos = payload.find("\"Port\":");
            if (portPos != std::string::npos) {
                portPos += 7;
                size_t portEnd = payload.find_first_of(",}", portPos);
                if (portEnd != std::string::npos) {
                    try {
                        port = std::stoi(payload.substr(portPos, portEnd - portPos));
                    } catch (...) {}
                }
            }

            // Get sender IP
            char senderIP[INET_ADDRSTRLEN];
            inet_ntop(AF_INET, &senderAddr.sin_addr, senderIP, sizeof(senderIP));

            // Check if name contains "OBS" (case-insensitive)
            if (!name.empty() && port > 0 && port <= 65535) {
                std::string nameLower = name;
                std::transform(nameLower.begin(), nameLower.end(), nameLower.begin(), ::tolower);

                if (nameLower.find("obs") != std::string::npos) {
                    std::lock_guard<std::mutex> lock(discoveryMutex_);
                    std::string key = std::string(senderIP) + ":" + std::to_string(port);

                    bool isNew = discoveredServices_.find(key) == discoveredServices_.end();

                    // Known services are refreshed; new ones only while there is room
                    if (!isNew || discoveredServices_.size() < MAX_DISCOVERED_SERVICES) {
                        TeleportService service;
                        service.name = name;
                        service.address = senderIP;
                        service.port = port;
                        service.lastSeen = std::chrono::steady_clock::now();
                        discoveredServices_[key] = service;

                        if (isNew) {
                            logger_.info("Discovered: '{}' at {}:{}", name, senderIP, port);
                        }
                    }
                }
            } else {
                logger_.debug("Invalid discovery packet from {}: {}", senderIP, payload);
            }
        }

        // Remove stale services
        {
            std::lock_guard<std::mutex> lock(discoveryMutex_);
            auto now = std::chrono::steady_clock::now();
            for (auto it = discoveredServices_.begin(); it != discoveredServices_.end(); ) {
                auto elapsed = std::chrono::duration_cast<std::chrono::seconds>(now - it->second.lastSeen).count();
                if (elapsed > 10) {
                    it = discoveredServices_.erase(it);
                } else {
                    ++it;
                }
            }
        }
    }
}

} // namespace capture