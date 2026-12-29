# TB2Depth · 双目实时深度图

TB2Depth 是为 **WN CAMERA TB2** 双目相机编写的 Windows C++ 应用。导入相机的双目标定文件后，即可查看实时深度图、用鼠标读取任意有效像素的深度，并将当前帧保存为 **16 位单通道 PNG**。像素值直接表示毫米，例如 `1250` 表示该点在校正左相机坐标系中的光轴深度为 **1.25 m**。

在一台 TB2 上实测，驱动报告的最高分辨率为 **2560 × 720**（左右拼接）。程序按该模式采集，生成 **1280 × 720** 深度图，本机短测约 **19–20 FPS**。窗口底部显示当前设备的最高分辨率、实际采集分辨率、深度图尺寸和处理帧率。

## 从源码运行

准备 Windows x64、Visual Studio 2022（「使用 C++ 的桌面开发」、v143 工具集、Windows SDK）以及 **OpenCV 5.1.0 Windows x64** 开发包。

在包含 `TB2Depth.sln` 的目录打开 **Developer PowerShell for VS 2022**。将第一行改为本机的 OpenCV `build` 目录，该目录下应有 `include` 和 `x64\vc16\lib\opencv_world510.lib`。

```powershell
$env:OpenCVBuild = 'C:\opencv\build'
msbuild .\TB2Depth.sln /p:Configuration=Release /p:Platform=x64
.\bin\Release\TB2Depth.exe
```

工程会把 `opencv_world510.dll` 复制到可执行文件旁。也可以在设置好 `OpenCVBuild` 的同一终端打开 `TB2Depth.sln`，在 Visual Studio 中选择 **Release | x64** 生成。

## 查看和保存深度

1. 连接 WN CAMERA TB2，关闭其他正在占用相机的采集程序。
2. 启动 TB2Depth，点击 **导入标定 YML**，选择这台相机自己的 `stereo.yml`。程序会枚举设备支持的模式，并打开与标定尺寸匹配的左右拼接视频流。
3. 将鼠标移到预览图上读取光轴深度。预览采用 **0.2–3 m** 的固定色标，近处为暖色，远处为冷色，黑色表示无有效深度。超出色标的有效像素使用端点颜色，保存时仍保留其毫米值。
4. 点击 **保存 16 位深度 PNG**，选择保存位置。文件记录点击时的那一帧，默认文件名为 `depth-mm.png`。

## 标定文件

可直接使用相机标定工作台生成的水平双目 `stereo.yml`。程序读取以下 OpenCV YAML 字段：

| 字段 | 含义 |
| --- | --- |
| `image_width`、`image_height` | **单眼**标定尺寸。例如每眼 1280 × 720，对应采集帧 2560 × 720。 |
| `K1`、`D1`、`K2`、`D2` | 左右相机的内参矩阵和畸变系数。 |
| `R1`、`R2`、`P1`、`P2`、`Q` | 双目校正旋转矩阵、投影矩阵及视差到三维坐标的重投影矩阵。 |
| `translation_unit` | 必须为 `m`。程序按米解释重投影结果，再将深度转换为毫米。 |
| `swapped` | `0` 表示拼接帧左半幅为左目，`1` 表示交换左右半幅；缺省为 `0`。 |
| `valid_roi_left`、`valid_roi_right` | 可选的左右校正有效区域，用于排除边缘无效匹配。 |

要使用相机的最高分辨率，请导入在该模式下生成的标定文件。如果标定使用了较低分辨率，程序会使用对应模式；设备无法提供该尺寸时，状态栏会给出提示。

## 读取 16 位 PNG

保存格式为 `uint16`，尺寸与单眼标定图像一致。**0 表示无效像素**。下面的 Python 示例保留原始位深，并读取中心像素：

```python
import cv2

depth_mm = cv2.imread("depth-mm.png", cv2.IMREAD_UNCHANGED)
if depth_mm is None:
    raise FileNotFoundError("depth-mm.png")

h, w = depth_mm.shape
z = int(depth_mm[h // 2, w // 2])
print(f"中心深度：{z} mm" if z else "中心像素无有效深度")
```

深度计算使用 OpenCV 完成左右图校正，在单眼原始分辨率上用 `StereoSGBM` 求视差，再用 `Q` 换算光轴深度。白墙、反光表面和只被一侧镜头看到的区域较难匹配；初次测试可让两个镜头同时对准纹理清晰的静止物体。
