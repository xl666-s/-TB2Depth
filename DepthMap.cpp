#include "DepthMap.h"
#include <fstream>
#include <algorithm>
#include <cmath>

DepthMap::DepthMap(const std::filesystem::path& path) {
    std::ifstream in(path,std::ios::binary);
    if (!in) throw std::runtime_error("无法读取标定文件。");
    std::string yaml(std::istreambuf_iterator<char>(in),{});
    cv::FileStorage f(yaml,cv::FileStorage::READ|cv::FileStorage::MEMORY);
    if (!f.isOpened() || f["Q"].empty() || std::string(f["translation_unit"])!="m")
        throw std::runtime_error("请选择含 Q 矩阵、平移单位为米的双目标定文件 stereo.yml。");
    eye={int(f["image_width"]),int(f["image_height"])};
    if (eye.width<64 || eye.height<8 || eye.width>16383 || eye.height>16383 ||
        int64_t(eye.width)*eye.height>32000000)
        throw std::runtime_error("标定文件中的单眼分辨率无效。");
    int order=int(f["swapped"]);
    if (order!=0 && order!=1) throw std::runtime_error("标定文件中的左右顺序无效。");
    swapped=order!=0;
    auto matrix=[&](const std::string& key) {
        cv::Mat m=f[key].mat();
        if (m.empty() || (m.type()!=CV_64F && m.type()!=CV_32F) || !cv::checkRange(m))
            throw std::runtime_error("标定矩阵缺失或无效："+key);
        m.convertTo(m,CV_64F);
        return m;
    };
    auto Q=matrix("Q");
    if (Q.size()!=cv::Size(4,4)) throw std::runtime_error("Q 应为 4 × 4 矩阵。");
    q=Q;
    if (q(2,3)<=0 || q(3,2)==0 || q(2,0)!=0 || q(2,1)!=0 || q(2,2)!=0 ||
        q(3,0)!=0 || q(3,1)!=0) throw std::runtime_error("需要 OpenCV 水平双目校正生成的 Q。");
    const cv::Rect full({},eye);
    for (int i=0;i<2;++i) {
        auto suffix=std::to_string(i+1);
        auto k=matrix("K"+suffix),d=matrix("D"+suffix),r=matrix("R"+suffix),p=matrix("P"+suffix);
        if (k.size()!=cv::Size(3,3) || r.size()!=cv::Size(3,3) || p.size()!=cv::Size(4,3) ||
            k.at<double>(0,0)<=0 || k.at<double>(1,1)<=0 ||
            (i==1 && std::abs(p.at<double>(0,3))<=std::abs(p.at<double>(1,3))))
            throw std::runtime_error("请选择水平双目相机的有效标定参数。");
        cv::initUndistortRectifyMap(k,d,r,p,eye,CV_16SC2,map1[i],map2[i]);
        valid[i]=full;
        auto roi=f[i?"valid_roi_right":"valid_roi_left"];
        if (!roi.empty()) {roi>>valid[i]; valid[i]&=full;}
    }
    int disparities=std::min(128,((eye.width/2)/16)*16);
    double infinityDisp=-q(3,3)/q(3,2);
    if (!std::isfinite(infinityDisp) || std::abs(infinityDisp)>eye.width)
        throw std::runtime_error("无效的视差偏移。");
    int minDisp=q(3,2)>0 ? int(std::floor(infinityDisp)) : int(std::ceil(infinityDisp))-disparities+1;
    matcher=cv::StereoSGBM::create(minDisp,disparities,5,8*25,32*25,1,31,10,75,2,cv::StereoSGBM::MODE_SGBM_3WAY);
}

DepthFrame DepthMap::compute(const cv::Mat& frame) {
    if (frame.size()!=cv::Size(2*eye.width,eye.height))
        throw std::runtime_error("实际拼接帧分辨率与标定参数不符。");
    cv::Mat gray,rect[2],fixed;
    if (frame.type()==CV_8UC3) cv::cvtColor(frame,gray,cv::COLOR_BGR2GRAY);
    else if (frame.type()==CV_8UC4) cv::cvtColor(frame,gray,cv::COLOR_BGRA2GRAY);
    else if (frame.type()==CV_8UC1) gray=frame;
    else throw std::runtime_error("相机输出了不支持的像素格式。");
    for (int i=0;i<2;++i) {
        int off=(swapped?1-i:i)*eye.width;
        cv::remap(gray.colRange(off,off+eye.width),rect[i],map1[i],map2[i],cv::INTER_LINEAR);
    }
    matcher->compute(rect[0],rect[1],fixed);
    DepthFrame out{cv::Mat::zeros(eye,CV_16UC1),{}};
    cv::Mat intensity=cv::Mat::zeros(eye,CV_8U);
    const int invalid=(matcher->getMinDisparity()-1)*16;
    cv::parallel_for_(cv::Range(valid[0].y,valid[0].br().y),[&](const cv::Range& rows) {
        for (int y=rows.start;y<rows.end;++y) {
            auto disp=fixed.ptr<short>(y);
            auto mm=out.millimeters.ptr<uint16_t>(y);
            auto colors=intensity.ptr<uchar>(y);
            if (y<valid[1].y || y>=valid[1].br().y) continue;
            for (int x=valid[0].x;x<valid[0].br().x;++x) {
                if (disp[x]<=invalid) continue;
                double d=disp[x]/16.,rightX=x-d;
                if (rightX<valid[1].x || rightX>valid[1].br().x-1) continue;
                double w=q(3,2)*d+q(3,3);
                if (w<=0) continue;
                double z=1000.*q(2,3)/w;
                if (!(z>=1 && z<=65535)) continue;
                mm[x]=static_cast<uint16_t>(z+.5);
                colors[x]=cv::saturate_cast<uchar>((3000.-z)*(255./2800.));
            }
        }
    });
    cv::Mat color;
    cv::applyColorMap(intensity,color,cv::COLORMAP_TURBO);
    color.setTo(0,out.millimeters==0);
    cv::cvtColor(color,out.preview,cv::COLOR_BGR2BGRA);
    return out;
}
