#pragma once
#include <opencv2/core.hpp>
#include <vector>

struct CameraMode {
    cv::Size size;
    double fps;
    int fourcc;
};
struct CameraModes {
    int index;
    std::vector<CameraMode> modes; // Largest frame first, then fastest rate.
};
CameraModes findTB2();
