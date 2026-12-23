# Snow Shot 个人维护版

一款面向 **Windows x64** 的截图与录屏工具。打开就能用，无需注册或登录 Snow Shot，也没有会员、充值或付费解锁。

我从 1.9.3 版开始独立维护这个分支，不再跟踪或合并上游更新。今后的每一次更新，都会从我自己日常使用中遇到的问题和实际感受出发。

## 这个版本改了什么

| 方面 | 变化 |
| --- | --- |
| 账号与设置 | 移除登录、账号页面和云端设置同步，保留本地设置及导入、导出。 |
| 收费与服务 | 移除应用内付费入口和账号校验，默认不连接原项目的后端。保留免费在线翻译，也可以使用自己的 AI 服务。 |
| AI 翻译与识图 | 补全提供商的接口地址预设。没有配置 Snow Shot 服务器时，也可以直接选择自己添加的模型。 |
| 构建与更新 | 仅通过 GitHub Actions 构建 Windows x64 完整版，不再提供 macOS 和 Linux 构建。关闭原项目的自动更新，后续版本手动下载。 |

## 下载与使用

1. 打开 [Windows x64 构建记录](https://github.com/letmedothis/snow-shot/actions/workflows/windows.yml)，选择最近一次成功的运行。
2. 在页面底部的 **Artifacts** 中下载 `Snow-Shot-Windows-x64` 并解压。下载构建产物可能需要登录 GitHub，使用软件无需登录。
3. 运行 `*-offline.exe` 安装，或解压 `*-portable.zip` 后运行 `bin/snow_shot.exe`。两种文件都附带 SHA-256 校验值。

首次打开可以在「全局快捷键」里设置常用按键。区域截图、滚动长截图、标注、贴图、录屏、本地 OCR 和二维码识别都无需 AI 密钥。

## 用自己的 API Key 翻译或识图

只想提取图片里的文字，直接使用本地 OCR 即可。需要翻译时，可以选择免费在线翻译，也可以按下面的步骤添加自己的模型。

1. 打开「设置 → 网络与连接 → 自定义 AI 模型 → 添加模型」。
2. 先选「提供商类型」，再核对「API URL」。内置 DeepSeek、OpenAI、通义千问、豆包、Kimi、Gemini 和 GLM 的地址预设，也可以填写兼容 OpenAI Chat Completions 的接口根地址。应用会自动拼接 `/chat/completions`。
3. 填入自己的「API 密钥」，在「API 模型」中选择或手动输入服务商提供的模型 ID，再填写便于辨认的「模型名称」。
4. **文字翻译**可使用文本模型，例如在 DeepSeek 选择可用的文本模型，保存后在「翻译服务」中选中它。
5. **图片识别**需要模型本身支持图片输入。添加这类模型时打开「视觉支持」，保存后在表格、公式识别或图片转 Markdown、HTML 时选择它。仅打开开关无法让纯文本模型读图。

原有的专用文档识别等服务需要另行配置兼容的服务器。普通 AI 模型的密钥填写在「自定义 AI 模型」中即可。

**费用与隐私**　在线翻译会将待翻译的内容发给所选服务，在线识图会发送图片。第三方 API 可能按用量计费，费用由服务商收取。密钥保存在本机，请勿分享含密钥的配置文件或截图。

## 开发与反馈

推送到 `main` 会触发 [Windows 工作流](.github/workflows/windows.yml)，也可以在 Actions 页面手动运行。详见[开发说明](docs/development.md)。

[查看提交记录](https://github.com/letmedothis/snow-shot/commits/main/) · [反馈问题](https://github.com/letmedothis/snow-shot/issues)

## 致谢

感谢 [mg-chao/snow-shot](https://github.com/mg-chao/snow-shot) 的作者和贡献者开源 Snow Shot，让我能在这个基础上继续改进。感谢哔哩哔哩提供 [Index Translate](https://index-translate.bilibili.com/) 免费翻译服务。

## 许可证

Snow Shot 采用 [GPL-3.0-or-later](snow_shot/COPYRIGHT) 许可证。各组件及第三方依赖保留各自的许可证，详见[仓库许可范围](LICENSE.md)和[第三方声明](snow_shot/THIRD_PARTY_NOTICES.md)。
