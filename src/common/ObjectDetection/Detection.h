#ifndef DETECTION_H
#define DETECTION_H
#include <opencv2/core.hpp>

struct Detection {
    cv::Rect bbox;
    float confidence;
    int class_id;

    Detection() : bbox(), confidence(0.0f), class_id(-1) {}
    Detection(const cv::Rect& box, float conf, int cls_id)
        : bbox(box), confidence(conf), class_id(cls_id) {}
};

#endif //DETECTION_H
