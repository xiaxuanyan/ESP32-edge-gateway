# GitHub 上传本地工程整体流程与常用命令速查

本文整理了在 **GitHub 已新建好空仓库** 的前提下，把本地工程文件夹上传到 GitHub 的完整原理、操作步骤、日常常用命令以及新手高频踩坑排查方法。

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
- **远程仓库（GitHub）**：云端备份与协作中心，只有执行 `git push` 或 `git pull` 时才联网同步。

---

## 二、整体流程：把本地工程传到已建好的 GitHub 空库

> 前提：你在 GitHub 上已经新建了一个**空仓库**（先不要在网页上勾选初始化 README 或 `.gitignore`），并复制了它的 HTTPS 地址（例如：`https://github.com/<你的用户名>/<新仓库名>.git`）。

### 步骤 0：上传前准备（每台新电脑一般只需做一次）

1. **确认终端路径正确**：先确保终端当前路径就是你的工程根目录（例如 `C:\Users\15902\Desktop\rtos-edge-gateway`）。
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

### 步骤 2：以后日常更新的 3 步循环

首次关联完成后，以后每次改完代码只需要重复这 3 步：

1. **看一眼改动了哪些文件**：
   ```powershell
   git status
   ```
2. **打包并提交到本地仓库**：
   ```powershell
   git add .
   git commit -m "feat: 说明本次做了什么"
   ```
3. **推送到 GitHub**（因为之前加过 `-u`，后面直接写 `git push` 就行）：
   ```powershell
   git push
   ```

---

## 三、高频常用 Git 命令速查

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
| `git add .` | 把当前目录下所有改动放进暂存区（遵守 `.gitignore`） | 确认 `git status` 干净后，一键全部暂存 |
| `git commit -m "说明"` | 把暂存区内容封箱存档到本地仓库 | 完成一个小功能或修好一个 Bug 时 |
| `git commit --amend --no-edit` | 把刚暂存的遗漏/删除补进**上一次**提交（不改说明） | 刚提交完发现漏了一个文件或误提交文件，**且还没 push** |
| `git rm <文件名>` | 从硬盘和 Git 版本跟踪中同时删除文件 | 想彻底删掉某个不需要的已跟踪文件时 |

### 3. 远程连接与同步

| 命令 | 用途 | 什么时候用 |
| :--- | :--- | :--- |
| `git remote add origin <仓库URL>` | 首次绑定 GitHub 远程仓库地址并命名为 `origin` | 新工程第一次连 GitHub 时 |
| `git remote set-url origin <正确URL>` | 修改已存在的 `origin` 远程地址 | 之前绑定错了网址需要更正时 |
| `git push -u origin main` | 推送本地 `main` 到远程并记住默认关联 | 第一次把本地分支推上 GitHub 时 |
| `git push` | 把本地新提交同步到 GitHub | 绑定过 `-u` 之后的日常推送 |
| `git pull` | 把 GitHub 上的最新改动拉取合并到本地 | 在网页改了文件，或换电脑继续开发前 |

### 4. 分支管理（个人学习够用版）

| 命令 | 用途 | 什么时候用 |
| :--- | :--- | :--- |
| `git branch` | 查看本地有哪些分支，当前在哪个分支 | 确认自己是不是在 `main` 上 |
| `git switch -c <新分支名>` | 新建并切换到新分支（如 `feat/wifi-mqtt`） | 准备开发一个不确定会不会改乱的新功能时 |
| `git switch main` | 切回 `main` 主分支 | 准备合并功能或回到稳定版本时 |
| `git merge <分支名>` | 把指定分支的成果合并到当前所在分支 | 新功能调通后，切回 `main` 把它合进来 |

### 5. 撤销与后悔药

| 命令 | 用途 | 什么时候用 |
| :--- | :--- | :--- |
| `git restore <文件名>` | 放弃工作区修改，恢复到上次提交时的样子 | 文件改乱了想直接还原（注意：未提交修改会丢失） |
| `git restore --staged <文件名>` | 把已经 `git add` 进暂存区的文件撤回工作区 | 不小心把不该提交的文件放进了暂存区 |

---

## 四、常见坑与排查清单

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
   - **如果地址没错**：说明在 GitHub 建库时勾选了初始化 README / `.gitignore` / License，远端已有初始提交：
     - 想保留远端初始文件：先执行 `git pull origin main --allow-unrelated-histories`，再 `git push -u origin main`。
     - 不需要远端初始文件（仅限刚建的新仓库）：执行 `git push -u origin main --force`。

4. **不小心把临时文件或不需要的文件提交进去了**
   - **还没 `git push` 到云端**：用 `git rm <文件名>` 删掉，再执行 `git commit --amend --no-edit` 修正上一次提交。
   - **已经 `git push` 上去了**：直接用 `git rm <文件名>` 删除，再正常执行一次 `git commit -m "chore: remove ..."` 和 `git push` 即可。

5. **Windows 下看到 `warning: LF will be replaced by CRLF`**
   - **原因**：Windows 和 Linux/macOS 文本换行符标准不同，Git 在按配置自动转换。
   - **解决**：这是**正常提示，不是报错**，无需处理。

6. **误传编译产物或密码的预防**
   - 每次 `git add .` 前先敲一遍 `git status`，养成习惯看一眼列表里有没有出现 `build/`、`sdkconfig`、密码配置文件；如果有，先补充进 `.gitignore` 再提交。
