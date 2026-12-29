#pragma once
#include <opencv2/opencv.hpp>
#include <filesystem>

struct DepthFrame {
    cv::Mat millimeters; // CV_16UC1, zero means invalid
    cv::Mat preview;     // BGRA for the Windows display
};

class DepthMap {
    cv::Size eye;
    bool swapped;
    cv::Mat map1[2],map2[2];
    cv::Rect valid[2];
    cv::Matx44d q;
    cv::Ptr<cv::StereoSGBM> matcher;
public:
    explicit DepthMap(const std::filesystem::path& file);
    cv::Size eyeSize() const { return eye; }
    DepthFrame compute(const cv::Mat& sideBySide);
};
