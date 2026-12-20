#pragma once

// Windows Header Management
// This header ensures proper inclusion order for Windows headers
// to prevent conflicts between winsock2.h and mswsock.h

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif

#ifndef NOMINMAX
#define NOMINMAX
#endif

// Include socket headers in correct order before windows.h
#include <winsock2.h>
#include <mswsock.h>
#include <windows.h>