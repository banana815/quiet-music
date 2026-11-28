QuietMusic Native — 原生实验版

目标：Windows 原生窗口，仅歌曲搜索和播放控制，不使用 WebView2、Electron、Edge、网页封装或后台 iTunes。
状态：实验集成；本机已通过静音订阅播放和控制验证。范围及资源数据见 VALIDATION.txt。

使用
1. 解压完整便携包，运行 QuietMusicNative.exe，保留 backend 子目录。
2. 准备播放核心：此操作会单独下载锁定哈希的 Apple 专有运行库。
3. 连接账户：由你在第三方本地窗口完成 Apple 账户和验证码输入。
4. 输入歌曲/歌手，按 Enter 搜索账户地区的 Apple Music 完整曲库。
5. 双击歌曲播放；可暂停/继续、上一首/下一首、拖动进度、调整音量。
   搜索当前最多显示 25 条结果。返回新的搜索结果不会覆盖当前播放队列，直到双击新歌。

实现与限制
- 界面为 C++/Win32，静态 CRT，无 .NET 或浏览器运行时。
- 播放核心为 InkCitrus/apple-music-native-core，固定提交：
  f732912783bce13e49a4521af73cbe18356972ff
- 这是通过兼容层使用 Apple Android 原生库的非官方实现，不是官方 Windows MusicKit SDK。
- 登录表单由第三方核心提供，不是 Apple 托管的网页；密码/验证码经本地管道传入原生库。
- 运行库来自第三方 GitHub 镜像。哈希校验可以固定文件版本，但不证明 Apple 官方来源或再分发授权。
- 本发布包不包含 Apple 专有运行库、账户数据或媒体文件。核心自身开源组件的许可证和对应源码位于 backend。
- 完整播放需要有效 Apple Music 订阅及地区可用曲目，不降级为试听，也不提供下载。
- 仅请求 stereo AAC 256 kbps，减少无损/高采样率解码开销；曲目不支持该格式时会报错，不改播预览。
- 只在播放/缓冲时每秒请求一次状态；空闲/暂停停止轮询，不下载封面/MV/歌词，不预取下一首。
- 窗口初开时不启动核心；首次搜索或其他实际操作才启动。已启动核心随窗口关闭退出。
- 播放核心自身仍会占用资源。必须把 QuietMusicNative、amcore、native-helper 一起计量，不能仅报前端内存。
- 单实例；关闭窗口会结束本程序的播放核心进程树。账户文件保留供下次登录使用。
- 会话保存在 %LOCALAPPDATA%\QuietMusicNative\session，应用目录设置当前用户、管理员和 SYSTEM 的访问权限。
  上游会话令牌是磁盘文件，并非 DPAPI 加密；不要共享此目录或将其提交到仓库。
- Windows 手动代理按当前用户设置传给核心子进程，不更改系统代理。复杂 PAC 配置可能需要自行设置 HTTPS_PROXY。

从源码构建（Windows x64）
需要 PowerShell 7、Visual Studio C++ 桌面开发工具、CMake。
  pwsh -File scripts/build-native.ps1 -RunTests
此命令使用同一份 CMake 附带的 CTest，无需另行将 Visual Studio 的 CMake 目录加入 PATH。
生成 artifacts/native/QuietMusicNative.exe。backend 核心需单独准备，并保持目录结构。
下载固定的公开上游 CI 包（需要已登录 gh）：
  pwsh -File scripts/fetch-native-core.ps1
  pwsh -File scripts/package-native.ps1 -CoreBundlePath artifacts/native-core-extracted/apple-music-native-core
CI 产物可能过期；可从上述固定提交按上游说明构建，不应无验证地改用其他二进制版本。
GitHub Actions 中 native-frontend-only-win-x64 只含前端与说明，不含 backend；完整便携包必须通过 package-native.ps1 生成。
需要自行复测订阅播放时，参见 native/tests/LIVE_TEST.txt；该测试不属于默认构建或CI，不会自行登录。

资源测试
分别记录“未登录空闲”“已登录空闲”“实际播放”“暂停”的数据。
  ./scripts/measure-resources.ps1 -ProcessName @('QuietMusicNative','amcore','native-helper') -Label '实际播放' -OutputPath artifacts/native-playback.json
工作集可能重复计算共享页；私有提交内存也不等于驻留 RAM。不要通过强行清空工作集制造更低数值。

来源
https://developer.apple.com/cn/musickit/
https://github.com/InkCitrus/apple-music-native-core/tree/f732912783bce13e49a4521af73cbe18356972ff
https://github.com/nlohmann/json/tree/v3.12.0
