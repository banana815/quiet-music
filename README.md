# QuietMusic

面向 Windows 的极简 Apple Music 播放器。使用系统 Microsoft Edge 的独立应用窗口打开 Apple Music 官方网页，保留搜索和音乐播放控制，隐藏封面及 MV 入口。不捆绑浏览器，不需要 Apple 开发者密钥。

## 使用

1. 从仓库的 Releases 下载 `QuietMusic-win-x64.zip`，解压后运行 `QuietMusic.exe`。
2. 在应用内的 Apple 官方登录页面登录自己的 Apple 账户。
3. 搜索歌曲并播放。完整曲目需要有效的 Apple Music 订阅；未订阅时由 Apple 提供试听。

需要 Windows 10/11、已安装的 Microsoft Edge 和可访问 Apple Music 的网络。发布包包含 .NET 运行时，无需另行安装 .NET。首次登录及地区确认需要用户自己完成。

登录状态保存在 `%LOCALAPPDATA%\QuietMusic\EdgeProfile`，与日常使用的 Edge 配置分开。应用不复制浏览器 Cookie，不读取或保存 Apple 密码，也不上传账户资料到自己的服务器。退出应用窗口后结束该窗口的播放。

## 范围与限制

- 本应用是官方网页的精简外壳，音频、账户授权和版权保护均由 Apple Music 与 Edge 处理。
- 保留官方歌曲搜索、播放/暂停、切歌及音量控制；不提供 MV、封面展示或离线下载。
- 不承诺无损或空间音频，播放质量和曲目可用性以官方网页及账户所在地区为准。
- 页面精简规则依赖 Apple 的网页结构，官方改版后可能需要更新应用。
- 自动化检查不能代替订阅账户实测。完整曲目的登录与受保护音频播放需要使用自己的有效订阅验证。

已在 Windows 本机验证搜索、官方 30 秒试听（播放进度前进）、暂停、封面/MV 隐藏和 Widevine 可用性，8 项自动化检查通过。尚未使用订阅账户验证完整曲目。

若出现地区提示，选择与 Apple Music 订阅相同的地区；登录按钮由官方页面提供，首次载入可能需要稍等片刻。

## 从源码运行

安装 .NET 10 SDK，在仓库根目录运行：

```powershell
dotnet run --project src/QuietMusic/QuietMusic.csproj
```

构建及运行检查：

```powershell
dotnet build src/QuietMusic/QuietMusic.csproj --configuration Release
dotnet run --project tests/QuietMusic.Tests --configuration Release
```

安装 Node.js 24 后，可对正在运行的应用执行 `node tests/browser-smoke.mjs` 做网页集成检查；`--play` 会搜索 Coldplay 并播放第一首结果，`--pause` 暂停，`--close` 关闭应用的专用 Edge 窗口。检查不读取登录凭据，也不替代订阅歌曲验证。

打包便携版：

```powershell
pwsh -File scripts/publish.ps1
```

输出为 `artifacts/QuietMusic-win-x64/QuietMusic.exe`、ZIP 包及 SHA-256 校验文件。也可传入 `-Runtime win-arm64` 构建 ARM64 版本；须在对应设备验证。

GitHub Actions 会在推送和拉取请求时构建、检查并上传 Windows 包。推送 `v*` 标签后会创建包含便携包的 Release。源码和发布包不含浏览器配置、账户数据或密钥。

本项目与 Apple Inc. 无隶属关系。Apple Music 为 Apple Inc. 的商标。
