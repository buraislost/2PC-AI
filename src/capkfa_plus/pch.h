#pragma once

// Windows configuration - must be before Windows.h
#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <Windows.h>
#include <d3d11.h>
#include <dxgi1_2.h>
#include <winsock2.h>
#include <ws2tcpip.h>

// STL
#include <string>
#include <vector>
#include <array>
#include <memory>
#include <functional>
#include <chrono>
#include <thread>
#include <mutex>
#include <atomic>
#include <unordered_map>
#include <map>
#include <optional>
#include <algorithm>
#include <cstdint>
#include <variant>
#include <span>
#include <queue>
#include <future>

// Third-party
#include <spdlog/spdlog.h>
#include <opencv2/core.hpp>
#include <opencv2/imgproc.hpp>
#include <boost/asio.hpp>
