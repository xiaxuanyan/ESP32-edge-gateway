# GitHub 首次上传、分支开发与推送指南

首次把本地工程上传到 GitHub 空仓库时，按第二节操作。**ESP32-edge-gateway 已经关联 GitHub，日常开发直接看[第三节](#三功能分支开发与推送)。**

---

## 一、先懂原理：Git 四区域模型

使用 Git 时，你的文件会在下面四个区域之间流转：

```text
  [1. 工作区]                [2. 暂存区]                [3. 本地仓库 (.git)]              [4. 远程仓库 (GitHub)]
电脑里的真实工程文件         准备打包的“纸箱”             本地“历史档案室”                 云端“总档案室”
(代码、README.md 等)
       │                         │                             │                                 │
       ├─── git add . ──────────►│                             │                                 │
       │   (挑文件装箱，          ├─── git commit -m "..." ────►│                                 │
       │    跳过 .gitignore)     │   (封箱存档，生成版本号)      ├─── git push -u origin main ────►│
       │                         │                             │   (验身份，只增量传云端缺少的版本) │
```

- **工作区**：你平时打开编辑器的真实文件夹。
- **暂存区**：提交前的“草稿箱 / 打包箱”，决定这一次要把哪些改动放进历史记录。
- **本地仓库（`.git` 目录）**：存放每一次 `commit` 的完整快照，**断网也能提交和回退**。
- **远程仓库（GitHub）** 保存已推送的提交。用 `git push` 上传本地提交，用 `git fetch` 获取远程更新，用 `git pull` 获取更新并整合到当前分支。

---

## 二、整体流程：把本地工程传到已建好的 GitHub 空库

> 前提：你在 GitHub 上已经新建了一个**空仓库**（先不要在网页上勾选初始化 README 或 `.gitignore`），并复制了它的 HTTPS 地址（例如：`https://github.com/<你的用户名>/<新仓库名>.git`）。

### 步骤 0：上传前准备（每台新电脑一般只需做一次）

1. **确认终端路径正确**：先确保终端当前路径就是你的工程根目录（例如 `C:\Users\15902\Desktop\ESP32-edge-gateway`）。
2. **检查 Git 用户名和邮箱**：
   - 推荐用单条命令查看，避免列表过长进入翻页预览模式：
     ```powershell
     git config user.name
     git config user.email
     ```
   - 如果没有输出，再设置：
     ```powershell
     git config --global user.name "你的名字"
     git config --global user.email "你的邮箱"
     ```
3. **先准备好 `.gitignore`**：
   - 在首次 `git add` 之前放好 `.gitignore`，把 `build/`、`sdkconfig`、本地密码文件、编辑器缓存（如 `.vscode/`）提前排除在外。

---

### 步骤 1：首次上传 6 步完整流程

按顺序在工程根目录终端执行：

1. **初始化本地仓库**（生成隐藏的 `.git` 文件夹）：
   ```powershell
   git init
   ```
   - 注意：若目录是从旧工程复制的，或之前已有 `.git`，重新执行 `git init` **不会清空**原来的 `origin` 绑定。
2. **检查待提交文件**（确认没有混入 `build/` 或无关临时文件）：
   ```powershell
   git status
   ```
3. **把文件加入暂存区**（`.gitignore` 中的文件会自动跳过）：
   ```powershell
   git add .
   ```
4. **提交到本地仓库，生成第一个版本记录**：
   ```powershell
   git commit -m "chore: init repo"
   ```
5. **把本地默认分支名对齐为 `main`**：
   ```powershell
   git branch -M main
   ```
6. **绑定远程仓库地址、核对并首次推送**（把 `<你的新仓库HTTPS地址>` 换成刚新建的仓库地址）：
   ```powershell
   git remote add origin <你的新仓库HTTPS地址>
   git remote -v
   git push -u origin main
   ```
   - 推送前看一眼 `git remote -v`，确认指向的是当前新仓库；如果 `git remote add` 报错 `remote origin already exists`，改用 `git remote set-url origin <你的新仓库HTTPS地址>` 覆盖后再推。
   - 首次推送时，Windows 凭据管理器通常会弹出浏览器登录授权窗口，确认授权即可。
   - 推送完成后刷新 GitHub 网页，看到文件出现即代表彻底打通。

---

## 三、功能分支开发与推送

**开发期间只推送当前功能分支。模块测试通过后，切回 `main` 合并并推送，再从更新后的 `main` 创建下一个功能分支。** 以下命令在工程根目录的 PowerShell 中分段执行。任何一步报错，先停下来处理。

### 1. 从 WiFi 和 MQTT 的提交图看合并方式

最初合并 WiFi 时用了 `git merge --ff-only "WiFi架构"`。当时 `main` 直接前移到 WiFi 的最后一次提交，代码已经合入，但没有单独的合并提交，所以图上是一条直线。普通的 `git merge` 默认也会在能快进时选择快进。

后来补建合并提交时，已有的 MQTT 和 Modbus 提交仍保留原来的父提交，分支起点没有跟着移动。因此，每次都先合并当前模块，再从合并后的 `main` 创建下一个分支。

本工程希望保留每个模块的合并记录。下图从左往右读，`M1` 和 `M2` 分别是 WiFi 和 MQTT 的合并提交。

```text
main       A-----------M1-----------M2
            \         /  \         /  \
WiFi         W1-----W2    \       /    \
MQTT                       Q1---Q2      \
Modbus                                   B1---B2
```

| 操作 | 本工程的用法 |
| --- | --- |
| `git pull --ff-only` | 同步当前分支与它跟踪的远程分支。双方各有新提交时停下来检查，避免自动生成合并提交。 |
| `git merge --no-ff Modbus` | 在 `main` 上合入 Modbus 的新提交。即使能快进，也创建一个合并提交，保留分叉和汇合点。 |

**推送和合并是两件事。** 推送 `Modbus` 只更新 GitHub 上的 `Modbus`。本地合并后，还要推送 `main` 才会更新 GitHub 上的主分支。合并不会自动删除功能分支。

### 2. 日常开发时推送到自己的分支

以已有的 `Modbus` 分支为例。开始工作前先用 `git status -sb` 查看当前分支。切换分支前确认工作区干净，以免把未提交的改动带到其他分支。

```powershell
git switch Modbus
git pull --ff-only
git branch -vv
```

确认带 `*` 的一行是 `Modbus`，并显示 `[origin/Modbus]`。每完成一项改动，就重复下面的提交和推送步骤。示例只暂存 Modbus 组件，按实际改动选择路径和提交说明。

```powershell
git status -sb
git add -- components/modbus_master/
git diff --cached
```

检查暂存内容，确认没有无关文件、密码或编译产物后再提交并推送。

```powershell
git commit -m "完善 Modbus 保持寄存器读取和超时处理"
git push
```

如果只修改了本指南，用 `git add -- github/github-upload-guide.md` 暂存，提交说明可以写成 `完善功能分支开发与推送流程`。新分支首次推送时用 `-u` 建立跟踪关系，见第 4 步。

### 3. 模块测试通过后合并到 main

确认功能分支的改动已提交、已推送，工作区干净，再切回 `main`。最后一条命令列出 Modbus 中尚未合入主分支的提交。

```powershell
git switch main
git pull --ff-only
git log --oneline main..Modbus --
```

核对提交列表后，在 `main` 上执行合并。若出现冲突，先解决冲突并完成合并，或用 `git merge --abort` 取消本次合并。

```powershell
git merge --no-ff Modbus -m "合并Modbus通信分支"
```

在合并后的 `main` 上重新编译并验证功能。通过后再推送，检查分支状态和提交图。

```powershell
git push origin main
git status -sb
git log --oneline main..Modbus --
git log --graph --oneline --decorate --all
```

合并和推送成功后，用三个结果核对。

- `git status -sb` 显示 `## main...origin/main`，没有 `ahead` 或 `behind`，说明本地与刚更新的远程跟踪分支一致。
- `git log --oneline main..Modbus --` 此时应没有输出，说明 `main` 已包含 Modbus 的全部提交。
- 提交图中能看到 Modbus 汇入 `main`。也可以在 VS Code 的「图表」中选择「全部」查看。合并前如果 `main` 还没有其他新提交，图上暂时显示为直线是正常的。

### 4. 从合并后的 main 创建下一个分支

假设下一个模块叫 `DataCollect`，执行时换成实际分支名。明确指定 `main` 为起点，避免从上一个功能分支的末尾继续开发。

```powershell
git switch main
git pull --ff-only
git switch -c DataCollect main
git push -u origin DataCollect
```

以后重复第 2、3 步时，把命令里的 `Modbus` 换成 `DataCollect`，暂存路径也换成实际修改的文件。

---

## 四、高频常用 Git 命令速查

### 1. 状态查看与排查

| 命令 | 用途 | 什么时候用 |
| :--- | :--- | :--- |
| `git status` | 查看当前分支、哪些文件被修改/新增/已暂存 | **最高频**：每次 `add` 和 `commit` 前都看一眼 |
| `git log --oneline` | 用一行一条的方式查看历史提交记录 | 想看做过哪些版本、回看提交记录时 |
| `git diff` | 查看工作区具体改了哪几行代码（未 `add` 前） | 提交前确认自己没有改错或留调试垃圾 |
| `git remote -v` | 查看当前绑定的远程仓库名称和网址 | 首次 `push` 前，或怀疑仓库地址绑错时 |

### 2. 提交与文件管理

| 命令 | 用途 | 什么时候用 |
| :--- | :--- | :--- |
| `git add <文件名>` | 只把指定文件放进暂存区 | 只想提交某几个特定文件时 |
| `git add .` | 把当前目录下的改动放进暂存区 | 确认 `git status` 列出的改动都属于本次提交时 |
| `git diff --cached` | 查看已暂存的具体修改 | 提交前核对本次要上传的内容 |
| `git commit -m "说明"` | 把暂存区内容封箱存档到本地仓库 | 完成一个小功能或修好一个 Bug 时 |
| `git commit --amend --no-edit` | 把刚暂存的遗漏/删除补进**上一次**提交（不改说明） | 刚提交完发现漏了一个文件或误提交文件，**且还没 push** |
| `git rm <文件名>` | 从硬盘和 Git 版本跟踪中同时删除文件 | 想彻底删掉某个不需要的已跟踪文件时 |

### 3. 远程连接与同步

| 命令 | 用途 | 什么时候用 |
| :--- | :--- | :--- |
| `git remote add origin <仓库URL>` | 首次绑定 GitHub 远程仓库地址并命名为 `origin` | 新工程第一次连 GitHub 时 |
| `git remote set-url origin <正确URL>` | 修改已存在的 `origin` 远程地址 | 之前绑定错了网址需要更正时 |
| `git push -u origin <分支名>` | 推送指定分支并设置同名远程跟踪关系 | 第一次把该分支推上 GitHub 时 |
| `git push` | 按本工程的跟踪关系推送当前分支 | 已用 `-u` 设置同名上游后的日常推送 |
| `git pull --ff-only` | 获取远程更新，只允许快进 | 开始开发前或切回 `main` 准备合并时 |

### 4. 分支管理（个人学习够用版）

| 命令 | 用途 | 什么时候用 |
| :--- | :--- | :--- |
| `git branch -vv` | 查看当前分支、最近提交和跟踪的远程分支 | 推送前确认目标分支 |
| `git switch -c <新分支名> main` | 从本地 `main` 新建并切换到功能分支 | 上一模块合并、主分支同步后 |
| `git switch main` | 切回 `main` 主分支 | 准备合并功能或回到稳定版本时 |
| `git merge --no-ff <分支名>` | 把功能分支的新提交合入当前分支并保留合并记录 | 测试通过并切回 `main` 后 |
| `git log --graph --oneline --decorate --all` | 查看分支、提交和合并关系 | 核对功能分支的起点和合并位置 |

### 5. 撤销与后悔药

| 命令 | 用途 | 什么时候用 |
| :--- | :--- | :--- |
| `git restore <文件名>` | 放弃工作区修改，恢复到上次提交时的样子 | 文件改乱了想直接还原（注意：未提交修改会丢失） |
| `git restore --staged <文件名>` | 把已经 `git add` 进暂存区的文件撤回工作区 | 不小心把不该提交的文件放进了暂存区 |

---

## 五、常见坑与排查清单

1. **终端左下角出现 `:` 卡住不能输入命令**
   - **原因**：命令输出太长（如 `git config --global --list` 或 `git log`），Git 自动打开了分页预览器 `less`。
   - **解决**：先按回车确认掉任何意外提示，切换到**英文输入法**，按一下小写 **`q`** 即可退出回到命令行。

2. **`git remote add` 报错 `remote origin already exists` 或 `URL rejected: Bad hostname`**
   - **原因**：`origin` 已经绑定过（或者填错了地址/占位符）。
   - **解决**：不要再 `add`，改用修改命令：
     ```powershell
     git remote set-url origin <你的正确仓库HTTPS地址>
     ```
     然后用 `git remote -v` 核对无误后再 `git push -u origin main`。

3. **`git push` 报错 `! [rejected] main -> main (fetch first)`**
   - **第一步先用 `git remote -v` 核对地址**：如果指向了之前的旧仓库，按第 2 条用 `git remote set-url` 改对再推（不要对着旧仓库强推）。
   - 地址正确时，先执行 `git fetch origin`，再用 `git log --graph --oneline --decorate --all` 检查远端新增的提交。日常推送被拒绝时不要用 `--force` 覆盖远端。
   - 本地 `main` 只落后于远端时，切回 `main` 后执行 `git pull --ff-only origin main`。如果双方各有新提交，先核对并整合差异，验证后再推送。
   - 仅当首次建库时 GitHub 单独初始化了 README 等文件，且确认需要保留两套独立历史，才在本地 `main` 上执行 `git pull --no-rebase origin main --allow-unrelated-histories`。解决可能的冲突后，再执行 `git push -u origin main`。

4. **不小心把临时文件或不需要的文件提交进去了**
   - **还没 `git push` 到云端**：用 `git rm <文件名>` 删掉，再执行 `git commit --amend --no-edit` 修正上一次提交。
   - **已经 `git push` 上去了**：直接用 `git rm <文件名>` 删除，再正常执行一次 `git commit -m "chore: remove ..."` 和 `git push` 即可。

5. **Windows 下看到 `warning: LF will be replaced by CRLF`**
   - **原因**：Windows 和 Linux/macOS 文本换行符标准不同，Git 在按配置自动转换。
   - **解决**：这是**正常提示，不是报错**，无需处理。

6. **误传编译产物或密码的预防**
   - 每次 `git add .` 前先敲一遍 `git status`，养成习惯看一眼列表里有没有出现 `build/`、`sdkconfig`、密码配置文件；如果有，先补充进 `.gitignore` 再提交。
