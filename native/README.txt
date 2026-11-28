QuietMusic Native 0.3.0 — 原生实验版

目标：Windows 原生文字窗口，搜索歌曲、专辑和歌单并播放，不使用 WebView2、Electron、Edge、网页封装或后台 iTunes。
状态：实验集成；本机已通过静音订阅播放和控制验证。范围及资源数据见 VALIDATION.txt。

使用
1. 解压完整便携包，运行 QuietMusicNative.exe，保留 backend 子目录。
2. 准备播放核心：此操作会单独下载锁定哈希的 Apple 专有运行库。
3. 连接账户：由你在第三方本地窗口完成 Apple 账户和验证码输入。
4. 选择歌曲、专辑或歌单后输入关键词，按 Enter 搜索账户地区的 Apple Music 完整曲库；“更多”加载下一页。
   “我的歌单”读取已登录账户的歌单，不修改云端资料库；“播放队列”查看本次会话的待播歌曲。
5. 双击专辑或歌单查看完整曲目，可整张/整单播放或从所选歌曲开始；返回可继续浏览搜索结果。
   双击歌曲播放；可暂停/继续、上一首/下一首、拖动进度、调整音量。
   浏览或搜索不会覆盖正在播放的队列。支持将歌曲加入本地队列、删除非当前项和清空待播歌曲。
   无地区播放权限、没有曲库映射的上传歌曲等不可播放条目会明确标注，整单播放时跳过；不降级为试听。
6. 最小化或点击窗口关闭按钮会收起到系统托盘，音乐继续播放。
   从托盘图标恢复窗口；要停止后台播放并退出程序，请右键托盘图标选择“退出”。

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
- 前台播放/缓冲时每秒请求一次状态；进入托盘后降低进度检查频率，继续检测曲目结束并切换队列。
  空闲/暂停停止轮询，不下载封面/MV/歌词，不预取下一首。
- 进入托盘后销毁搜索框、列表等子控件并释放界面字体，恢复窗口时重建；隐藏窗口不再绘制界面。
- 窗口初开时不启动核心；首次搜索或其他实际操作才启动。关闭窗口只收起到托盘，不结束已启动的核心。
- 播放核心自身仍会占用资源。必须把 QuietMusicNative、amcore、native-helper 一起计量，不能仅报前端内存。
  托盘模式减少界面资源和状态查询，播放所需的核心、解码器及缓冲仍需驻留；不能据此前端变化推断总内存大幅降低。
- 单实例；托盘菜单“退出”会停止播放并结束本程序的播放核心进程树。账户文件保留供下次登录使用。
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
分别记录“未登录空闲”“已登录空闲”“前台实际播放”“托盘实际播放”“暂停”的数据。
对比前台与托盘时使用相同曲目、音质和取样时长，并分别报告前端及全部核心进程的总量。
  ./scripts/measure-resources.ps1 -ProcessName @('QuietMusicNative','amcore','native-helper') -Label '实际播放' -OutputPath artifacts/native-playback.json
工作集可能重复计算共享页；私有提交内存也不等于驻留 RAM。不要通过强行清空工作集制造更低数值。
0.3.0 修正采样脚本的 CPU 小数取整错误，记录原始累计 CPU 秒数和增量。旧版脚本生成的 CPU 数字全部无效，内存数据不受影响。

来源
https://developer.apple.com/cn/musickit/
https://github.com/InkCitrus/apple-music-native-core/tree/f732912783bce13e49a4521af73cbe18356972ff
https://github.com/nlohmann/json/tree/v3.12.0
