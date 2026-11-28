# QuietMusic Native

Windows 原生 Apple Music 极简播放器：搜索完整曲库、播放/暂停、切歌、进度和音量，支持系统托盘后台播放。C++/Win32 界面，不使用 WebView2、Electron、Edge 或后台 iTunes；不加载封面、MV 和歌词。

## 使用

1. 从 [Releases](https://github.com/banana815/quiet-music/releases) 下载原生实验版 QuietMusic-native-experimental-win-x64.zip。
2. 解压，运行 QuietMusicNative.exe，保留 backend 子目录。
3. 首次点击“准备播放核心”，再点击“连接账户”，自行在本地账户窗口完成登录。
4. 输入歌曲或歌手，按 Enter 搜索；双击结果播放。

需要 Windows 10/11 x64、有效 Apple Music 订阅及可访问 Apple 服务的网络。搜索覆盖账户地区的完整目录，每次显示最多 25 条结果。固定使用 AAC，不降级到试听。

关闭或最小化窗口会转入系统托盘，音乐继续播放。点击托盘图标或再次启动程序可恢复窗口；右键托盘可以暂停、切歌，选择“退出（停止播放）”才会彻底退出。窗口的系统菜单也提供退出命令。

## 实现与验证

Apple 没有提供 Windows 原生 MusicKit SDK。本项目使用固定版本的 [apple-music-native-core](https://github.com/InkCitrus/apple-music-native-core/tree/f732912783bce13e49a4521af73cbe18356972ff)，经兼容层调用 Apple Android 原生运行库。这是非官方实验集成，服务变化可能影响可用性。

登录窗口由第三方核心提供，并非 Apple 托管的登录网页；运行库由第三方镜像单独下载。源码和发行包不含 Apple 专有运行库、账户数据或媒体。请阅读 [完整说明](native/README.txt) 中的来源、账户存储和许可限制。账户令牌保存在受当前 Windows 用户权限保护的本地目录，不是 DPAPI 加密文件。

已使用本地订阅账户验证目录搜索、完整曲目播放、跳转超过 30 秒、暂停和恢复，以及隐藏到托盘后播放进度继续前进。协议与窗口生命周期测试 10 项通过。验证范围和资源测量见 [验证记录](native/VALIDATION.txt)。这不代表所有歌曲、地区和音频设备均已测试。

资源统计需要包含界面、amcore 和 native-helper。转后台后释放子控件和字体，停止界面刷新；正常播放每 5 秒检查一次状态，临近结尾或缓冲时每秒检查，以便自动切歌。空闲/暂停停止轮询；不预取下一曲。播放核心仍保留，后台模式不意味着释放全部播放内存。

## 构建

安装 PowerShell 7、Visual Studio C++ 桌面开发工具和 CMake，在仓库根目录执行：

    pwsh -File scripts/build-native.ps1 -RunTests
    pwsh -File scripts/fetch-native-core.ps1
    pwsh -File scripts/package-native.ps1 -CoreBundlePath artifacts/native-core-extracted/apple-music-native-core

下载脚本需要已登录 GitHub CLI，固定上游 CI 包的提交和 SHA-256；CI 包过期时需按固定提交自行构建。构建和测试不需要账户，下载/打包脚本不会登录账户或启动播放。

GitHub Actions 的 native-frontend-only-win-x64 只含界面，完整便携包在 Releases。核心开源依赖的许可证及对应源码随包保留。

## 旧版

v0.1.0 是已被此原生版替代的 Edge 实验方案，历史源码仍位于 src/、tests/；它不满足无浏览器要求，请下载原生版。旧版自动发行仅接受 legacy-v* 标签。

本项目与 Apple Inc. 无隶属关系。Apple Music 为 Apple Inc. 的商标。
