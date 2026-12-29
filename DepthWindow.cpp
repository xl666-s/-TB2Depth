#include <windows.h>
#include <windowsx.h>
#include <commdlg.h>
#include <wrl/client.h>
#include "CameraModes.h"
#include "DepthMap.h"
#include <atomic>
#include <fstream>
#include <iomanip>
#include <mutex>
#include <sstream>
#include <thread>

namespace fs=std::filesystem;
using Clock=std::chrono::steady_clock;

std::wstring wide(const char* s) {
    int n=MultiByteToWideChar(CP_UTF8,0,s,-1,nullptr,0);
    if (!n) return L"未知错误";
    std::wstring w(n,L' ');
    MultiByteToWideChar(CP_UTF8,0,s,-1,w.data(),n);
    w.resize(n-1);
    return w;
}
std::wstring dimensions(cv::Size s) {
    return std::to_wstring(s.width)+L" × "+std::to_wstring(s.height);
}
fs::path selectFile(HWND owner,bool save) {
    wchar_t path[32768]{};
    if (save) wcscpy_s(path,L"depth-mm.png");
    OPENFILENAMEW o{sizeof(o)};
    o.hwndOwner=owner; o.lpstrFile=path; o.nMaxFile=_countof(path);
    o.lpstrFilter=save?L"16 位深度 PNG\0*.png\0":L"双目标定文件 (*.yml;*.yaml)\0*.yml;*.yaml\0";
    o.lpstrTitle=save?L"保存毫米深度图":L"导入双目标定参数";
    o.lpstrDefExt=save?L"png":L"yml";
    o.Flags=OFN_EXPLORER|OFN_NOCHANGEDIR|OFN_PATHMUSTEXIST|(save?OFN_OVERWRITEPROMPT:OFN_FILEMUSTEXIST);
    if (save?GetSaveFileNameW(&o):GetOpenFileNameW(&o)) return path;
    if (CommDlgExtendedError()) throw std::runtime_error("无法打开文件选择窗口。");
    return {};
}

struct Display {
    DepthFrame frame;
    std::wstring status;
    uint64_t sequence=0;
};

class Stream {
    std::atomic<bool> stopping{false};
    std::mutex mutex;
    Display latest;
    std::thread worker;
    void publish(DepthFrame frame,std::wstring status) {
        std::lock_guard<std::mutex> lock(mutex);
        latest={std::move(frame),std::move(status),latest.sequence+1};
    }
    void run(const fs::path& path) {
        HRESULT apartment=CoInitializeEx(nullptr,COINIT_APARTMENTTHREADED);
        try {
            DepthMap depth(path);
            auto camera=findTB2();
            cv::Size eye=depth.eyeSize(),need(2*eye.width,eye.height);
            auto best=camera.modes.front().size;
            cv::VideoCapture cap;
            cv::Mat raw;
            for (const auto& mode:camera.modes) {
                if (mode.size!=need || stopping.load()) continue;
                if (!cap.open(camera.index,cv::CAP_DSHOW)) break;
                if (mode.fps>0) cap.set(cv::CAP_PROP_FPS,mode.fps);
                cap.set(cv::CAP_PROP_FRAME_WIDTH,need.width);
                cap.set(cv::CAP_PROP_FRAME_HEIGHT,need.height);
                if (mode.fourcc) cap.set(cv::CAP_PROP_FOURCC,mode.fourcc);
                if (cap.read(raw) && raw.size()==need) break;
                cap.release(); raw.release();
            }
            if (raw.empty() || raw.size()!=need) {
                publish({},L"无法取得标定要求的拼接帧 "+dimensions(need)+L"；设备最高 "+
                    dimensions(best)+L"。请核对 YML 并关闭占用相机的程序。");
            } else {
                auto base=L"设备最高 "+dimensions(best)+L"　当前采集 "+dimensions(need)+L"　深度 "+dimensions(eye);
                if (best!=need) base+=L"（按标定尺寸；最高模式需对应 YML）";
                auto since=Clock::now();
                int count=0;
                std::wstring rate;
                while (!stopping.load()) {
                    auto frame=depth.compute(raw);
                    ++count;
                    double seconds=std::chrono::duration<double>(Clock::now()-since).count();
                    if (seconds>=1.) {
                        std::wostringstream fps; fps<<std::fixed<<std::setprecision(1)<<count/seconds;
                        rate=L"　"+fps.str()+L" FPS";
                        count=0; since=Clock::now();
                    }
                    publish(std::move(frame),base+rate);
                    if (!cap.read(raw) || raw.empty()) throw std::runtime_error("摄像头已断开，请重新连接并导入标定文件。");
                }
            }
        } catch (const std::exception& e) { publish({},wide(e.what())); }
        if (SUCCEEDED(apartment)) CoUninitialize();
    }
public:
    ~Stream() { stop(); }
    void stop() {
        stopping=true;
        if (worker.joinable()) worker.join();
    }
    void start(const fs::path& path) {
        stop(); stopping=false;
        publish({},L"正在枚举 TB2 视频模式并打开相机…");
        worker=std::thread(&Stream::run,this,path);
    }
    Display snapshot() {
        std::lock_guard<std::mutex> lock(mutex);
        return latest;
    }
};

struct Window {
    Stream stream;
    HWND open{},save{},status{},sample{};
    HFONT font{};
    Display shown;
    RECT picture{};
    POINT mouse{-1,-1};
    void layout(HWND h) {
        RECT r; GetClientRect(h,&r);
        MoveWindow(open,12,10,152,32,TRUE); MoveWindow(save,174,10,178,32,TRUE);
        MoveWindow(sample,366,15,std::max(1L,r.right-376),25,TRUE);
        MoveWindow(status,12,r.bottom-29,std::max(1L,r.right-24),26,TRUE);
    }
    void poll(HWND h) {
        auto next=stream.snapshot();
        if (next.sequence==shown.sequence) return;
        if (next.status!=shown.status) SetWindowTextW(status,next.status.c_str());
        shown=std::move(next);
        EnableWindow(save,!shown.frame.millimeters.empty());
        InvalidateRect(h,nullptr,FALSE);
    }
    void samplePixel() {
        auto& mm=shown.frame.millimeters;
        std::wstring s=L"近暖远冷 · 黑色无效 · 色标 0.2–3 m";
        if (!mm.empty() && PtInRect(&picture,mouse)) {
            int x=MulDiv(mouse.x-picture.left,mm.cols,picture.right-picture.left);
            int y=MulDiv(mouse.y-picture.top,mm.rows,picture.bottom-picture.top);
            auto z=mm.at<uint16_t>(std::min(y,mm.rows-1),std::min(x,mm.cols-1));
            s=L"光轴深度　"+(z?std::to_wstring(z)+L" mm":std::wstring(L"无有效匹配"));
        }
        SetWindowTextW(sample,s.c_str());
    }
    void paint(HWND h) {
        PAINTSTRUCT ps; HDC dc=BeginPaint(h,&ps);
        RECT area; GetClientRect(h,&area); area.top=52; area.bottom-=35;
        FillRect(dc,&area,static_cast<HBRUSH>(GetStockObject(BLACK_BRUSH)));
        picture={};
        const auto& image=shown.frame.preview;
        if (!image.empty() && area.right>0 && area.bottom>area.top) {
            double scale=std::min(double(area.right)/image.cols,double(area.bottom-area.top)/image.rows);
            int w=std::max(1,int(scale*image.cols)),v=std::max(1,int(scale*image.rows));
            int x=(area.right-w)/2,y=(area.top+area.bottom-v)/2;
            picture={x,y,x+w,y+v};
            BITMAPINFO info{}; auto& b=info.bmiHeader;
            b.biSize=sizeof(b); b.biWidth=image.cols; b.biHeight=-image.rows;
            b.biPlanes=1; b.biBitCount=32;
            StretchDIBits(dc,x,y,w,v,0,0,image.cols,image.rows,image.data,&info,DIB_RGB_COLORS,SRCCOPY);
        }
        EndPaint(h,&ps);
        samplePixel();
    }
    void saveFrame(HWND h) {
        cv::Mat mm=shown.frame.millimeters;
        if (mm.empty()) return;
        auto file=selectFile(h,true);
        if (file.empty()) return;
        std::vector<uchar> bytes;
        if (!cv::imencode(".png",mm,bytes)) throw std::runtime_error("无法编码 16 位深度图。");
        std::ofstream out; out.exceptions(std::ios::failbit|std::ios::badbit); out.open(file,std::ios::binary);
        out.write(reinterpret_cast<const char*>(bytes.data()),bytes.size()); out.close();
    }
};
LRESULT CALLBACK events(HWND h,UINT msg,WPARAM wp,LPARAM lp) {
    auto* s=reinterpret_cast<Window*>(GetWindowLongPtrW(h,GWLP_USERDATA));
    if (msg==WM_NCCREATE) {
        s=static_cast<Window*>(reinterpret_cast<CREATESTRUCTW*>(lp)->lpCreateParams);
        SetWindowLongPtrW(h,GWLP_USERDATA,reinterpret_cast<LONG_PTR>(s));
    }
    if (!s) return DefWindowProcW(h,msg,wp,lp);
    try { switch(msg) {
    case WM_CREATE: {
        auto control=[&](const wchar_t* cls,const wchar_t* label,int id,DWORD flags) {
            return CreateWindowW(cls,label,WS_CHILD|WS_VISIBLE|flags,0,0,0,0,h,
                reinterpret_cast<HMENU>(static_cast<INT_PTR>(id)),GetModuleHandleW(nullptr),nullptr);
        };
        s->open=control(L"BUTTON",L"导入标定 YML",101,WS_TABSTOP);
        s->save=control(L"BUTTON",L"保存 16 位深度 PNG",102,WS_TABSTOP);
        s->sample=control(L"STATIC",L"",0,SS_LEFTNOWORDWRAP);
        s->status=control(L"STATIC",L"请选择该 TB2 相机的 stereo.yml。",0,SS_LEFTNOWORDWRAP);
        s->font=CreateFontW(-17,0,0,0,FW_NORMAL,FALSE,FALSE,FALSE,DEFAULT_CHARSET,0,0,CLEARTYPE_QUALITY,0,L"Microsoft YaHei UI");
        for (auto item:{s->open,s->save,s->sample,s->status}) SendMessageW(item,WM_SETFONT,reinterpret_cast<WPARAM>(s->font),TRUE);
        EnableWindow(s->save,FALSE); SetTimer(h,1,16,nullptr); return 0;
    }
    case WM_COMMAND:
        if (LOWORD(wp)==101 && HIWORD(wp)==BN_CLICKED) {
            auto file=selectFile(h,false);
            if (!file.empty()) {s->stream.start(file);s->poll(h);}
        } else if (LOWORD(wp)==102 && HIWORD(wp)==BN_CLICKED) s->saveFrame(h);
        return 0;
    case WM_TIMER: s->poll(h); return 0;
    case WM_MOUSEMOVE: s->mouse={GET_X_LPARAM(lp),GET_Y_LPARAM(lp)};s->samplePixel();return 0;
    case WM_SIZE: s->layout(h);return 0;
    case WM_PAINT: s->paint(h);return 0;
    case WM_GETMINMAXINFO: reinterpret_cast<MINMAXINFO*>(lp)->ptMinTrackSize={650,390};return 0;
    case WM_DESTROY: KillTimer(h,1);PostQuitMessage(0);return 0;
    }} catch(const std::exception& e) { MessageBoxW(h,wide(e.what()).c_str(),L"深度图",MB_ICONERROR);return 0; }
    return DefWindowProcW(h,msg,wp,lp);
}
int WINAPI wWinMain(HINSTANCE instance,HINSTANCE,PWSTR,int show) {
    SetProcessDPIAware();
    HRESULT com=CoInitializeEx(nullptr,COINIT_APARTMENTTHREADED);
    Window state;
    WNDCLASSW cls{};cls.hInstance=instance;cls.lpfnWndProc=events;cls.lpszClassName=L"TB2DepthWindow";
    cls.hCursor=LoadCursorW(nullptr,IDC_ARROW); cls.hbrBackground=GetSysColorBrush(COLOR_BTNFACE);
    RegisterClassW(&cls);
    HWND h=CreateWindowW(cls.lpszClassName,L"TB2 实时深度图",WS_OVERLAPPEDWINDOW|WS_CLIPCHILDREN,
        CW_USEDEFAULT,CW_USEDEFAULT,1160,760,nullptr,nullptr,instance,&state);
    if (h) {
        ShowWindow(h,show);
        MSG msg; while (GetMessageW(&msg,nullptr,0,0)>0) {
            if (!IsDialogMessageW(h,&msg)) {TranslateMessage(&msg);DispatchMessageW(&msg);}
        }
    }
    state.stream.stop();
    if (state.font) DeleteObject(state.font);
    if (SUCCEEDED(com)) CoUninitialize();
    return h?0:1;
}
