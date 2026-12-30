# 小米平板 6 Pro · macOS 双摄

适用机型为小米平板 6 Pro（liuqin，SM8475），8 GB 内存，256 GB 存储，天马屏。目标系统为 macOS 27.3（26C5035r）。

前摄按 IMX596 配置，后置主摄按 S5KJN1 配置。当前开发版包含传感器控制、CSI、IFE、缓冲区、IOKit 服务与 Core Media I/O 扩展源码。实机镜头型号、持续取帧和应用调用尚未验证。

## 构建

工作流从 [设备仓库](https://github.com/fangjiejiee/xiaomi-pad-6pro-2-macos/tree/d51c107c16dc8278d7a3c838b8062084a268e4fb) 取源码，应用板级配置和 USB 补丁，构建并预链接 XNU。构建机校验公开发行版的系统卷和图形组件。只传回使用接收方公钥加密的内核差分及校验清单，不提供刷机镜像。

摄像头控制需单独启用。默认不会采集图像。发布视频设备前需要验证时钟、电源、独占的地址转换资源、实际输出和已签名的系统扩展。

## 来源与许可

- [UniXNU](https://github.com/UniXNU/UniXNU) 与 [小米平板设备仓库](https://github.com/fangjiejiee/xiaomi-pad-6pro-2-macos)。
- 镜头配置参考 [liuqin 硬件资料](https://github.com/psych2090707/liuqin-fedora)、[高通 CCI](https://github.com/torvalds/linux/blob/master/drivers/i2c/busses/i2c-qcom-cci.c) 和 [S5KJN1](https://github.com/torvalds/linux/blob/master/drivers/media/i2c/s5kjn1.c)。
- 摄像头扩展参考 [一加平板项目](https://github.com/yzddmr6/onepluspad-2pro-macos)，保留[原许可](driver-src/userland/camera/LICENSE)。
- 各文件按其 SPDX 标识授权，见 [BSD-2-Clause-Patent](LICENSE) 和 [GPL-2.0](driver-src/drivers/LiuqinCamera/GPL-2.0.txt)。
