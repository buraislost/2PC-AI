//
// Created by admin on 7/18/2025.
//

#ifndef ENV_H
#define ENV_H

#include <string>
#include "optional"

inline std::optional<std::string> getEnvVar(const std::string& key) {
    char* buffer = nullptr;
    size_t size = 0;

    if (_dupenv_s(&buffer, &size, key.c_str()) == 0 && buffer != nullptr) {
        std::string result(buffer);
        free(buffer);  // Important: free the allocated memory
        return result;
    }

    return std::nullopt;
}

#endif //ENV_H
