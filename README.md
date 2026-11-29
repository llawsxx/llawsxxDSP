# llawsxxDSP

`llawsxxDSP` 是一个 Windows x64 VST2 音频效果插件，面向 OBS 和其他支持
VST2 的宿主。处理链顺序为：

```text
图形参数均衡器 -> 谐波激励 -> 卷积混响 -> 响度标准化 -> 前瞻限制器
```

五个 DSP 模块默认全部关闭，可以从插件界面顶部的一行总开关分别启用。

## 功能

- 图形参数均衡器：默认四个节点，可增删至最多 16 个节点，支持独立启停。
  提供 Bell、高通、低通、陷波、带通、低架和高架七种滤波器；显示各段及叠加响应曲线。
  频率 20–20000 Hz、增益 ±18 dB、Q 0.1–20，频率受采样率的奈奎斯特限制。
- 谐波激励：复用参考项目的四倍过采样、129 抽头 FIR 和奇偶谐波混合算法；
  包含 Frequency、Drive、Amount、Tone、Even 和 Output 六个参数。
- EQ 系数和激励参数采用约 5 ms 平滑过渡；关闭后的激励回到透明直通。
- 卷积混响：Room、Decay、Damping、Mix。
- BS.1770 风格响度标准化：目标 LUFS、目标 LRA、True Peak 上限、仅增大音量、
  5–50 ms 前瞻，以及 100–3000 ms 的目标增益更新间隔（默认 1000 ms）。
- 立体声联动前瞻限制器：输入增益、阈值、释放、Ceiling、Lookahead、
  Adaptive Release；Lookahead 最大 50 ms。
- 输入和输出实时 dB 电平条。
- 输入和输出 1.5 秒峰值保持及峰值 dB 数字。
- 响度校正增益、True Peak 保护增益和限制器增益实时显示。
- 输入和输出波形，可显示最近 1024、2048、4096、8192 或 16384 个采样点。
- 总开关及独立 Tab 按实际处理顺序排列：Graphic EQ、Exciter、Reverb、Loudness、Limiter。
- 参数支持宿主自动化、滑块调整和手动输入。
- 编辑界面会随 Windows 系统缩放和显示器 DPI 等比例缩放。

## 操作界面

Graphic EQ 中拖动彩色节点可调整频率及增益，滚轮调整选中节点的 Q。
双击曲线区域或点击 Add 添加节点；Remove 删除选中节点，Clear 清空所有节点。
使用左右箭头切换选中节点，点击 Type 循环切换七种类型，Node 开关单独旁通节点。
高通、低通、陷波和带通没有可调增益；其图形节点保持在 0 dB 线上。
Reset node 恢复 Bell、0 dB、Q=1 和启用状态，保留频率。
下方 Frequency、Gain、Q 滑块和数值框对应当前选中节点。

Exciter 的 Frequency 为高频激励起点（20–12000 Hz），Drive 为驱动量（0–24 dB），
Amount 为激励混合量（0–100%），Tone 为湿声低通频率（500–22000 Hz），
Even 为偶次谐波比例（0–100%），Output 为输出补偿（−12 至 +6 dB）。
默认值依次为 3000 Hz、12 dB、15%、16000 Hz、25%、0 dB。
Frequency 和 Tone 会在 DSP 中按当前采样率限制到安全范围；原声路径不额外增加延迟。

点击参数右侧的深色数值框即可手动输入实际数值。输入时不要求填写单位：

- 频率输入 Hz，例如 `1000`。
- 增益、阈值、Ceiling 和响度目标输入 dB，例如 `-14`。
- Room、Damping、Mix、Amount、Even 输入百分比，例如 `75`。
- Decay 输入秒，例如 `1.5`。
- Release 和 Lookahead 输入毫秒，例如 `100` 或 `5`。
- 响度 Update Interval 输入毫秒，例如 `1000`；以 100 ms 为步长调整。
- Q 和 LRA 直接输入数值。

按 Enter 提交，按 Esc 取消；输入框失去焦点时也会提交。超出合法范围的值会
自动限制到该参数的最小值或最大值。

启用“Boost Only”时，响度目标增益只会增加音量；True Peak 保护仍可能降低
瞬时输出。响度标准化和限制器的 Lookahead 都会增加延迟，同时启用时延迟相加，
插件会向宿主报告总延迟。

## 源码结构

```text
simpledsp_vst2.cpp       VST2 接口、参数映射和 DSP 处理链
simpledsp_editor.cpp     Win32 插件编辑器
simpledsp_editor.h       编辑器与 DSP 的数据接口
simpledsp_parameters.h   共享参数编号及 EQ 节点槽位
parametric_eq.c/.h       七种双精度双二阶滤波器及系数平滑
harmonic_exciter.c/.h    四倍过采样谐波激励
convolution_reverb.c     卷积混响
convolution_reverb.h
tests/vst2_smoke.cpp     DLL、音频处理、窗口和交互测试
tests/dsp_modules.cpp    EQ 响应、奇偶谐波、旁通与多采样率测试
third_party/VST_SDK_2.4  VST2 SDK
```

## 构建

推荐使用 Visual Studio 2022、Desktop development with C++ 工作负载和 CMake。

```powershell
cmake -S . -B build-vs -G "Visual Studio 17 2022" -A x64
cmake --build build-vs --config Release
ctest --test-dir build-vs -C Release --output-on-failure
```

生成文件：

```text
build-vs/Release/llawsxxDSP.dll
```

也可以使用 x64 MinGW-w64 和 Ninja，静态链接运行库以避免宿主加载到其他版本的
`libstdc++` / `libgcc`：

```powershell
cmake -S . -B build-mingw -G Ninja -DCMAKE_BUILD_TYPE=Release "-DCMAKE_SHARED_LINKER_FLAGS=-static" "-DCMAKE_EXE_LINKER_FLAGS=-static"
cmake --build build-mingw --parallel 4
ctest --test-dir build-mingw --output-on-failure
```

对应产物为 `build-mingw/llawsxxDSP.dll`。

SDK 默认从 `third_party/VST_SDK_2.4` 或 `third_party/vst2sdk` 查找，也可以指定：

```powershell
cmake -S . -B build-vs -DVST2_SDK="D:\path\to\VST_SDK_2.4"
```

## GitHub Actions 手动构建

仓库提供 `.github/workflows/build.yml`，仅通过 `workflow_dispatch` 手动触发，
不会在 push 或 pull request 时自动运行。

1. 将工作流文件推送到 GitHub 仓库的默认分支。
2. 打开仓库的 **Actions** 页面，选择 **Build Windows VST2**。
3. 点击 **Run workflow**，选择要构建的分支，填写新版本号（例如 `v1.0.0`）并运行。
4. 构建和测试成功后，工作流会为本次构建的提交创建同名标签和 GitHub Release，
   自动生成发布说明，并将 `llawsxxDSP.dll` 上传到 Release 附件。
   也可以在该次运行的 **Artifacts** 中下载
   `llawsxxDSP-windows-x64-Release`，解压得到同一份 DLL。

工作流使用 Windows Server 2022 和 Visual Studio 2022 构建 x64 Release，
静态链接 MSVC 运行库，并执行 `dsp_modules` 和 `vst2_smoke` 两项测试。
Actions 产物保留 30 天；构建或测试失败时不会上传 DLL 或发布 Release。
版本号必须采用 `v主版本.次版本.修订号` 格式，且对应标签不能已存在，避免覆盖旧版本。
工作流使用仓库自带的 `GITHUB_TOKEN` 和 `contents: write` 权限发布，无需额外配置 Secret。

## OBS 使用

将 `llawsxxDSP.dll` 复制到 OBS 可以访问的 VST2 目录，重新启动 OBS，然后在
音频源的“滤镜”中添加 VST 2.x 插件。

插件现在提供 123 个标准化参数。原有 32 个参数的编号和映射保持不变，新增参数
追加在后；每个节点使用固定槽位，增删节点不会改变其他节点的自动化编号。
宿主可保存并恢复节点存在状态、类型、启停和全部激励参数。
不同宿主对参数数量变化的旧预设兼容方式不同，升级前请备份场景或预设并核对恢复结果。
OBS 的场景集合通常位于：

```text
%APPDATA%\obs-studio\basic\scenes\
```

替换 DLL 后应重新启动 OBS，因为正在运行的进程会继续使用已经加载到内存中的
旧 DLL。

## 测试

`vst2_smoke` 会验证：

- VST2 入口和插件信息。
- 双声道音频处理输出。
- 默认关闭时的逐样本透明直通。
- 均衡器目标频率增益、响度提升、限制器上限和卷积混响尾音。
- 五个 DSP 默认关闭。
- 编辑器创建、关闭及重新打开。
- 模块开关、Tab、滑块、图形节点拖动、增删、16 节点上限、类型、旁通和手动输入框。
- 123 个参数在新实例中的恢复、新节点及激励的实际音频输出和采样率切换。

`dsp_modules` 额外验证七种滤波器、目标增益、极端频率/Q、奇偶谐波生成、
左右声道独立性、关闭后的透明直通，以及 8–192 kHz 采样率下的稳定性。

## 第三方代码

VST2 SDK 保存在 `third_party/VST_SDK_2.4` 并作为普通仓库文件跟踪。使用、修改
或分发 SDK 与插件时，请遵守该 SDK 目录内附带的许可条款。
