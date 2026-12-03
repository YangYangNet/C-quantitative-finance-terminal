# Git 操作陷阱

## 2026-12-03 直连 GitHub 推送失败，走本地代理才行

- **现象**：`git push origin main` 报
  `fatal: unable to access 'https://github.com/...': Recv failure: Connection was reset`。
  `Test-NetConnection github.com -Port 443` 却是 `True`。
- **原因**：TCP 能连上，但 TLS 握手阶段被重置（SNI 被阻断）；本机 Clash 混合端口 `7897` 可以正常出去。
- **对策**：临时指定代理
  ```powershell
  git -c http.proxy=http://127.0.0.1:7897 -c https.proxy=http://127.0.0.1:7897 push origin main
  ```
  想全局生效（影响所有仓库，代理端口变了要改）：
  ```powershell
  git config --global http.proxy http://127.0.0.1:7897
  ```
  验证：`curl.exe -s -o NUL -w "%{http_code}" -x http://127.0.0.1:7897 https://github.com/` 返回 200。
- **范围**：本机网络环境，2026-12-03。

## 2026-12-03 首次推送需要浏览器授权，且 `GCM_INTERACTIVE=never` 会直接失败

- **现象**：设了 `GCM_INTERACTIVE=never` 后推送报
  `fatal: Cannot prompt because user interactivity has been disabled` / `could not read Username for 'https://github.com'`。
- **原因**：本机凭据管理器里没有 github.com 账号，Git Credential Manager 需要弹一次浏览器 OAuth。
- **对策**：让它弹一次并点同意，GCM 会把凭据存起来，之后推送不再提示。检查是否有凭据：`cmdkey /list | Select-String github`（GCM 自己的存储未必列在 cmdkey 里，以"第二次推送不弹窗"为准）。
- **范围**：Git for Windows + GCM。

## 2026-12-03 用户级配置关了 TLS 校验

- **现象**：每次 HTTPS 操作都打印
  `warning: | TLS certificate verification has been disabled! |`。
- **原因**：`C:/Users/<user>/.gitconfig` 里有 `http.sslverify=false`。
- **对策**：`git config --global --unset http.sslverify`。配代理时尤其不要关校验——代理链路上任何人都能替换内容而 Git 不会报错。
- **范围**：本机用户配置。

## 2026-12-03 `core.autocrlf=true` 与 `.gitattributes` 的交互

- **现象**：`git add` 时提示 `CRLF will be replaced by LF the next time Git touches it`；`git status` 干净但工作区文件行尾和仓库里不一致。
- **原因**：Windows 安装 Git 默认 `core.autocrlf=true`（提交转 LF、检出转 CRLF）；仓库里 `.gitattributes` 写 `* text=auto` 加若干 `eol=lf`，两者叠加后：索引里是 LF，未声明 `eol=lf` 的文件检出回 CRLF。
- **对策**：判定以 `git ls-files --eol <path>` 为准（`i/lf w/lf attr/text eol=lf`）。要全仓库统一 LF，就在 `.gitattributes` 写 `* text=auto eol=lf`，然后重新检出。
- **范围**：Windows + Git for Windows。

## 2026-12-03 从历史里彻底移除一个目录（重写提交）

- **背景**：曾把 `docs/` 提交进仓库，后来要求文档不进版本库，且历史里也不能有。
- **做法**（先备份目录到仓库外，再执行；不可逆）：
  ```powershell
  git reset --soft <base-commit>      # 回到目标基线，改动留在索引
  git rm -r --cached docs --quiet     # 只从索引移除，磁盘文件保留
  # 编辑 README、.gitignore（加 docs/）
  git add -A
  git commit -m "chore: ..."
  git reflog expire --expire=now --all
  git gc --prune=now --quiet          # 清掉不可达对象，旧提交彻底消失
  ```
- **要点**：`reset --soft` 不会动工作区；`--cached` 才保留磁盘文件；`gc --prune=now` 之后 reflog 也救不回来，所以必须先备份。
- **范围**：本地仓库，未推送前执行；已推送过则需要 force-push 并通知协作者。

## 2026-12-03 推送成功但 pwsh 报 `[exit code: 1]`

- **现象**：`git push` 明明输出了 `a7a6581..1d0eea1  main -> main`，PowerShell 却报 `NativeCommandError`、退出码 1。
- **原因**：git 把警告（如 TLS 警告、CRLF 警告）写到 stderr，PowerShell 在 `2>&1` 合并时把它当错误记录。
- **对策**：不要只看退出码；用 `git status -sb`（无 `ahead` 即同步）或 `git ls-remote origin -h refs/heads/main` 与本地 `git rev-parse HEAD` 对比。
- **范围**：PowerShell 调用原生命令的通用现象。

> 返回 [踩坑与关键信息](README.md)
