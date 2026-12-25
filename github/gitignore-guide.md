# `.gitignore` 编写原理与实用指南

本文结合本项目的 ESP-IDF 工程配置，说明 `.gitignore` 的作用、编写原则、常用语法以及新手最容易踩的坑。

---

## 一、`.gitignore` 是什么

- **一句话定义**：`.gitignore` 是 Git 的**“忽略黑名单”**。
- **存放位置**：一般放在工程根目录（与 `.git` 文件夹同级），文件名必须严格叫 `.gitignore`（前面有个点，没有后缀）。
- **生效时机**：当你执行 `git status` 查看改动或 `git add .` 打包文件时，Git 会先对照 `.gitignore` 里的规则，把匹配到的文件或文件夹**自动跳过**，避免它们混进本地提交或传到 GitHub。

---

## 二、哪些文件该忽略、哪些不该忽略

### 1. 应该写进 `.gitignore` 的 3 大类

| 类别 | 判断标准 | ESP-IDF 常见例子 |
| :--- | :--- | :--- |
| **可重新生成的产物** | 只要有源码，在任何电脑上重新编译/拉取就能恢复，且体积通常很大 | `build/`、`*.bin`、`*.elf`、`*.map`、`managed_components/` |
| **敏感信息与本机配置** | 含 Wi-Fi 密码、IP、Token，或仅适用于自己这台电脑的局部配置 | `sdkconfig`、`sdkconfig.old`、`*secrets*.h`、`*local*.h`、`.env` |
| **IDE / 系统 / 脚本缓存** | 编辑器个人界面状态、操作系统缩略图索引、测试脚本临时缓存 | `.vscode/`、`.idea/`、`Thumbs.db`、`.DS_Store`、`__pycache__/`、`.venv/` |

### 2. 不应该忽略的关键文件（以 ESP-IDF 为例）

这些文件是别人（或你换一台电脑）拉下代码后**能正常复现和编译工程的必需品**，必须保留在 Git 里：
- **业务源码与头文件**：`main/`、`components/` 下的 `.c`、`.h` 文件
- **构建脚本**：根目录与各组件的 `CMakeLists.txt`、`Kconfig.projbuild`
- **通用配置与分区表**：`sdkconfig.defaults`（通用默认配置，不含密码）、`partitions.csv`
- **依赖锁定清单**：`idf_component.yml`、`dependencies.lock`（记录第三方组件精确版本）
- **工程说明与规则本身**：`README.md`、`.gitignore`

---

## 三、核心语法规则速查表

`.gitignore` 中**每行写一条规则**，Git 从上到下依次匹配：

| 语法写法 | 含义说明 | 示例与效果 |
| :--- | :--- | :--- |
| `# 文字` | 注释行，Git 直接跳过不解析 | `# ESP-IDF 构建产物与本地配置文件` |
| `文件名` | 忽略**任意层级目录**下同名的文件或目录 | `sdkconfig`：不管在哪一层，叫 `sdkconfig` 就忽略 |
| `目录名/` | 末尾带 `/` 表示**只匹配文件夹**（忽略整个目录及其内部所有内容） | `build/`：忽略整个 `build` 文件夹；不会误伤叫 `build` 的普通文件 |
| `*` | 匹配任意个字符（**不跨目录**，即不匹配 `/`） | `*.log` 忽略所有日志；`*secrets*.h` 忽略文件名包含 `secrets` 的 `.h` 文件 |
| `**` | 匹配**任意多层**目录 | `**/temp/*.txt`：匹配任意深度下 `temp/` 目录里的 `.txt` 文件 |
| `[abc]` | 匹配方括号里的任意**单个**字符 | `*.py[cod]`：等价于同时写 `*.pyc`、`*.pyo`、`*.pyd` |
| `/开头` | **仅匹配根目录**，不向下递归匹配子目录 | `/test.txt`：只忽略根目录下的 `test.txt`，保留 `docs/test.txt` |
| `!规则` | **白名单（反选）**：把前面被忽略的文件重新放出来 | 先写 `*.bin`，下一行写 `!release.bin`：忽略其他 `.bin`，但保留 `release.bin` |

> **反选规则的细节提醒**：如果**父目录本身已经被整体忽略**（例如先写了 `build/`），那么在后面写 `!build/app.bin` 是**无效**的——因为 Git 遇到忽略目录时不会再往里扫描。想单独保留某个文件，必须先放行目录或不要整目录忽略。

---

## 四、本项目 `.gitignore` 逐块解读

对照当前根目录的 `.gitignore`，各区块的作用如下：

1. **ESP-IDF 构建产物与本地配置文件**
   - `build/`、`*.bin`、`*.elf`、`*.map`：编译生成的中间目标文件和固件，体积大且随时可重新 `idf.py build` 生成。
   - `sdkconfig`、`sdkconfig.old`、`sdkconfig.ci`：运行 `idf.py menuconfig` 或 `set-target` 后在本机生成的完整配置，往往会带入本地 Wi-Fi 密码、MQTT 地址和本机路径。
   - `managed_components/`：乐鑫组件管理器下载的第三方组件缓存目录，不直接入库（只保留 `idf_component.yml` 和 `dependencies.lock`）。
   - *刻意保留*：`sdkconfig.defaults`（通用项目默认开关）未列入忽略名单。

2. **本地敏感信息与环境配置**
   - `*secrets*.h`、`*local*.h`、`.env`、`.env.*`：预留给本地私有头文件和环境变量文件，防止不小心把真实账号、密钥推上公开仓库。

3. **IDE 与编辑器缓存**
   - `.vscode/`、`.idea/`、`*.swp`、`*.swo`、`*~`：屏蔽 VS Code / JetBrains / Vim 产生的本机配置与临时交换文件（例如 `.vscode/` 里常包含绝对路径或个人扩展设置）。

4. **操作系统与临时日志文件**
   - `.DS_Store`（macOS）、`Thumbs.db` / `desktop.ini`（Windows）、`*.log`：系统自动生成的隐藏缩略图/桌面索引文件和串口抓包/调试日志。

5. **Python 辅助模拟/测试脚本缓存**
   - `__pycache__/`、`*.py[cod]`、`.venv/`、`venv/`：后续如果用 Python 写 PC 端模拟 Modbus 从站或 MQTT 测试脚本，自动屏蔽字节码缓存和虚拟环境目录。

---

## 五、新手最容易踩的 3 个坑与排查命令

### 坑 1：文件已经 `commit` 过，后来再写进 `.gitignore` 却不生效
- **原因**：**`.gitignore` 只对“尚未被 Git 跟踪”的文件生效**。如果之前已经把某个文件（比如 `sdkconfig`）提交进了历史，后续修改它时 Git 依然会跟踪变化。
- **解决办法**：只从 Git 跟踪列表移除，**保留硬盘上的真实文件**，然后重新提交：
  ```powershell
  # 如果是单个文件：
  git rm --cached sdkconfig

  # 如果是整个文件夹（例如 build/），需要加 -r：
  git rm -r --cached build/

  # 提交这次“取消跟踪”的改动：
  git commit -m "chore: stop tracking ignored files"
  ```

### 坑 2：搞不清某个文件为什么被忽略（或为什么没被忽略）
- **排查命令**：使用 `git check-ignore -v`，Git 会直接告诉你被 `.gitignore` 的哪一行命中：
  ```powershell
  git check-ignore -v sdkconfig
  ```
  - 有输出（例如 `.gitignore:5:sdkconfig	sdkconfig`）：说明第 5 行规则命中，已被忽略。
  - 无输出：说明当前没有任何规则忽略该文件。

### 坑 3：忘了配规则就 `git add .`，把临时文件一起打包了
- **预防习惯**：在敲 `git add .` 之前，固定先敲一遍 **`git status`**。只要在待提交列表里看到 `build/`、`sdkconfig`、个人缓存或未知文件，先补规则到 `.gitignore` 再打包。
