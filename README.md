![CutPulse 切削脉搏 · 加工监测与刀路回放](docs/cover.png)

**CutPulse 切削脉搏** 把主轴负载、进给和切削声谱标在刀路上。点选一个刀位，就能回看那一刻的加工数据。整批记录保存在设备上，加工时无需电脑。

当前支持 **WM-100**，运行于 **ESP-Mosaico**，通过局域网只读连接机床。

[**刀路回放**](docs/demo.html?raw=true) · [**设备外观**](docs/device.html?raw=true) · [使用指南](docs/guide.md) · [固件发布](https://github.com/mumchristmas/wm-100-mosaico/releases)

刀路回放和设备外观均为单文件演示。下载 HTML 后双击打开，离线可用。

## 从第一件记录到最后一件

在「负载」页点 **开始采集**。同一个程序重复运行，换刀、停机装夹都可以留在一份记录里。最后一件完成后，点 **结束保存**。

<p align="center"><a href="docs/workshop.jpg"><img src="docs/workshop.jpg" width="39.6%" alt="在 WM-100 回转台和主轴前手持 ESP-Mosaico 的现场照片"></a><a href="docs/device.html?raw=true"><img src="docs/plate.png" width="59.4%" alt="ESP-Mosaico 三维外观渲染，屏幕显示轴承座板上的负载峰值"></a></p>

**负载** 看最近 30 秒的进给曲线和 S、X、Y、Z、A、C 六路峰值。**声音** 看最近 8 秒的实时频谱。**3D** 可边采边看，双指缩放、平移，点选某处查看当时的频谱。

<p align="center"><img src="docs/load.png" width="31.9%" alt="进给曲线和六路负载"> <img src="docs/sound.png" width="31.9%" alt="麦克风实时频谱瀑布图"> <img src="docs/spectrum.png" width="31.9%" alt="放大局部刀路并查看选中点的频谱"></p>

## 找到负载最高的那一刀

[轴承座板示例](docs/demo.html?raw=true)包含 5 道工序、13,954 个刀位。打开时，白圈指向中央阶梯孔的负载峰值。切到「进给」或「主峰频率」，可以对照同一位置的变化。也可以只选「两侧通槽」，比较两条槽的切入和转弯。

[![浏览器中的轴承座板点云、选中刀位和对应的 96 频带声谱](docs/viewer.png)](docs/demo.html?raw=true)

实际加工后，在设备上按 **刀号 → 工序** 回看，或从 **连接 → 网页访问** 扫码查看完整点云，下载 WMJ、导出 CSV、管理记录。下载的文件可以用[离线查看器](WMJ-离线查看器.html?raw=true)继续分析。

---

[开发与构建](docs/development.md) · [版本号](version.txt) · [离线查看器](WMJ-离线查看器.html?raw=true)

现场照为实拍。设备外观为独立建模的示意图，参考[乐鑫硬件指南](https://docs.espressif.com/projects/esp-dev-kits/en/latest/esp32s31/esp-mosaico/user_guide.html)和[外壳资料](https://mosaico.ai/zh-hans/hardware/bzWKymkXPu95)。界面截图与刀路示例使用合成数据，供体验功能使用。
