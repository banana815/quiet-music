# QuietMusic Native

Windows 原生 Apple Music 极简播放器：搜索完整曲库中的歌曲、专辑和歌单，浏览我的歌单与当前播放队列，支持系统托盘后台播放。C++/Win32 界面，不使用 WebView2、Electron、Edge 或后台 iTunes；不加载封面、MV 和歌词。

## 使用

1. 从 [Releases](https://github.com/banana815/quiet-music/releases) 下载原生实验版 QuietMusic-native-experimental-win-x64.zip。
2. 解压，运行 QuietMusicNative.exe，保留 backend 子目录。
3. 首次点击“准备播放核心”，再点击“连接账户”，自行在本地账户窗口完成登录。
4. 选择歌曲、专辑或歌单，输入关键词后按 Enter；“加载更多”继续查看搜索结果。
5. 双击专辑或歌单查看全部曲目，再选择“全部播放”或双击某首开始。“我的歌单”读取当前账户的歌单。
6. “播放队列”可跳转歌曲、移除非当前项或清空待播；“加入所选”将歌曲追加到本机队列。浏览新内容不会打断原队列，也不修改云端歌单。

需要 Windows 10/11 x64、有效 Apple Music 订阅及可访问 Apple 服务的网络。搜索覆盖账户地区的完整目录，支持分页；专辑和歌单自动读取完整曲目，超过 5000 条会明确报错，不静默截断。不可播放或无法映射到曲库的上传歌曲会显示原因，整单播放时跳过并提示数量。固定使用 AAC，不降级到试听。

关闭或最小化窗口会转入系统托盘，音乐继续播放。点击托盘图标或再次启动程序可恢复窗口；右键托盘可以暂停、切歌，选择“退出（停止播放）”才会彻底退出。窗口的系统菜单也提供退出命令。

## 实现与验证

Apple 没有提供 Windows 原生 MusicKit SDK。本项目使用固定版本的 [apple-music-native-core](https://github.com/InkCitrus/apple-music-native-core/tree/f732912783bce13e49a4521af73cbe18356972ff)，经兼容层调用 Apple Android 原生运行库。这是非官方实验集成，服务变化可能影响可用性。

登录窗口由第三方核心提供，并非 Apple 托管的登录网页；运行库由第三方镜像单独下载。源码和发行包不含 Apple 专有运行库、账户数据或媒体。请阅读 [完整说明](native/README.txt) 中的来源、账户存储和许可限制。账户令牌保存在受当前 Windows 用户权限保护的本地目录，不是 DPAPI 加密文件。

v0.3.0 已使用本地订阅账户验证三类搜索及分页、专辑完整曲目、248 首歌单及我的歌单、整张播放、队列跳转与托盘自动续播。11 项隔离测试通过，其中目录 fixture 含 79 个检查；资源采样另有 3 项回归。验证范围和资源测量见 [验证记录](native/VALIDATION.txt)。这不代表所有歌曲、地区和音频设备均已测试。

资源统计需要包含界面、amcore 和 native-helper。转后台后释放子控件和字体，停止界面刷新；正常播放每 5 秒检查一次状态，临近结尾或缓冲时每秒检查，以便自动切歌。空闲/暂停停止轮询；不预取下一曲。播放核心仍保留，后台模式不意味着释放全部播放内存。

v0.3.0 修正了资源采样脚本的 CPU 取整错误，改为记录系统原始计数和差分。旧版脚本生成的 CPU 数字全部撤回，历史内存数据不受影响。本机各 60 秒重测：iTunes 最小化约 193 MiB / 0.32% CPU，QuietMusic 托盘约 253 MiB / 0.42% CPU。曲目和缓存不同，这些数据只作参考；没有证明 QuietMusic 比 iTunes 更省资源。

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
