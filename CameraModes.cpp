#include <windows.h>
#include <dshow.h>
#include <dvdmedia.h>
#include <wrl/client.h>
#include "CameraModes.h"
#include <opencv2/videoio.hpp>
#include <algorithm>

using Microsoft::WRL::ComPtr;

CameraModes findTB2() {
    ComPtr<ICreateDevEnum> devices;
    ComPtr<IEnumMoniker> list;
    if (FAILED(CoCreateInstance(CLSID_SystemDeviceEnum,nullptr,CLSCTX_INPROC_SERVER,IID_PPV_ARGS(&devices))) ||
        devices->CreateClassEnumerator(CLSID_VideoInputDeviceCategory,&list,0)!=S_OK)
        throw std::runtime_error("未检测到视频输入设备。");
    ComPtr<IMoniker> moniker;
    for (int index=0;list->Next(1,&moniker,nullptr)==S_OK;++index,moniker.Reset()) {
        ComPtr<IPropertyBag> properties;
        if (FAILED(moniker->BindToStorage(nullptr,nullptr,IID_PPV_ARGS(&properties)))) continue;
        VARIANT name; VariantInit(&name);
        properties->Read(L"FriendlyName",&name,nullptr);
        bool match=name.vt==VT_BSTR && name.bstrVal && wcsstr(name.bstrVal,L"WN CAMERA TB2");
        VariantClear(&name);
        if (!match) continue;
        ComPtr<IBaseFilter> source;
        ComPtr<ICaptureGraphBuilder2> builder;
        ComPtr<IGraphBuilder> graph;
        ComPtr<IAMStreamConfig> config;
        if (FAILED(moniker->BindToObject(nullptr,nullptr,IID_PPV_ARGS(&source))) ||
            FAILED(CoCreateInstance(CLSID_CaptureGraphBuilder2,nullptr,CLSCTX_INPROC_SERVER,IID_PPV_ARGS(&builder))) ||
            FAILED(CoCreateInstance(CLSID_FilterGraph,nullptr,CLSCTX_INPROC_SERVER,IID_PPV_ARGS(&graph))) ||
            FAILED(builder->SetFiltergraph(graph.Get())) || FAILED(graph->AddFilter(source.Get(),L"TB2")) ||
            FAILED(builder->FindInterface(&PIN_CATEGORY_CAPTURE,&MEDIATYPE_Video,source.Get(),IID_PPV_ARGS(&config))))
            throw std::runtime_error("无法读取 TB2 视频模式，请关闭其他占用相机的程序后重试。");
        int count=0,bytes=0;
        if (FAILED(config->GetNumberOfCapabilities(&count,&bytes)) || bytes<int(sizeof(VIDEO_STREAM_CONFIG_CAPS)))
            throw std::runtime_error("相机未提供视频模式信息。");
        std::vector<BYTE> caps(bytes);
        CameraModes result{index,{}};
        for (int i=0;i<count;++i) {
            AM_MEDIA_TYPE* type=nullptr;
            if (FAILED(config->GetStreamCaps(i,&type,caps.data())) || !type) continue;
            BITMAPINFOHEADER* info=nullptr;
            REFERENCE_TIME interval=0;
            if (type->formattype==FORMAT_VideoInfo && type->cbFormat>=sizeof(VIDEOINFOHEADER)) {
                auto v=reinterpret_cast<VIDEOINFOHEADER*>(type->pbFormat);
                info=&v->bmiHeader; interval=v->AvgTimePerFrame;
            } else if (type->formattype==FORMAT_VideoInfo2 && type->cbFormat>=sizeof(VIDEOINFOHEADER2)) {
                auto v=reinterpret_cast<VIDEOINFOHEADER2*>(type->pbFormat);
                info=&v->bmiHeader; interval=v->AvgTimePerFrame;
            }
            if (info && info->biWidth>0 && info->biWidth%2==0 && info->biHeight!=0) {
                auto minInterval=reinterpret_cast<const VIDEO_STREAM_CONFIG_CAPS*>(caps.data())->MinFrameInterval;
                if (minInterval>0) interval=minInterval;
                result.modes.push_back({{int(info->biWidth),int(std::abs(info->biHeight))},
                    interval>0?1e7/interval:0.,int(info->biCompression)});
            }
            if (type->pUnk) type->pUnk->Release();
            CoTaskMemFree(type->pbFormat); CoTaskMemFree(type);
        }
        std::stable_sort(result.modes.begin(),result.modes.end(),[](const CameraMode& a,const CameraMode& b) {
            if (a.size.area()!=b.size.area()) return a.size.area()>b.size.area();
            if (a.fps!=b.fps) return a.fps>b.fps;
            return a.fourcc==cv::VideoWriter::fourcc('M','J','P','G') && a.fourcc!=b.fourcc;
        });
        if (result.modes.empty()) throw std::runtime_error("未找到可用的左右拼接模式。");
        return result;
    }
    throw std::runtime_error("未找到 WN CAMERA TB2，请连接相机后重试。");
}
