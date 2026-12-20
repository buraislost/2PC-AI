#pragma once
#include <opencv2/core/mat.hpp>
#include <stdexcept>

class Frame {
public:
    Frame() = default;

    explicit Frame(const cv::Mat& mat) : mat_(mat) {
        if (mat_.empty()) {
            throw std::runtime_error("Invalid frame: empty matrix");
        }
    }

    // Zero-allocation update - just swap the Mat reference
    void UpdateMat(const cv::Mat& mat) {
        mat_ = mat;  // Just copies Mat header (8 bytes) and increments refcount
    }

    int GetWidth() const {
        return mat_.cols;
    }

    int GetHeight() const {
        return mat_.rows;
    }

    bool IsValid() const {
        return !mat_.empty();
    }

    // Direct access - no mutex, no conversion, no overhead
    const cv::Mat& GetMat() const {
        return mat_;
    }

private:
    cv::Mat mat_;
};