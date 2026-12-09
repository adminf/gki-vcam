# 用 GitHub Actions 编我们的私有内核（含 vcam 三驱动）

> 这个目录（`D:\gt5-ci`）只有 **约 100 KB**：驱动源码 + 两个 arm64 二进制 + 一个 workflow。
> 内核源码（1.5 GB）由 Actions 里的 `git clone` 自动拉，不用你上传。

## 一、为什么用 Actions

| 项 | 这台机器（你的 PC） | GitHub Actions |
|---|---|---|
| 内存 | 15.8 GB（Windows + WSL 抢） | **16 GB 独占** |
| 内核编译LTO | 换页假死（实测两次） | 关 LTO 后 4 核 8–15 分钟 |
| 成本 | — | 公开仓库**免费不限**，私有仓库 2000 分钟/月 |
| 产出 | Image 没出过 | artifact 直接下载 |

## 二、三步把它跑起来

### 步骤 1：建仓库（网页就行，不用装 git）

1. 打开 https://github.com/new
2. Repository name：`gki-vcam`（随意）
3. 选 **Private**（或 Public，Public 的 Actions 分钟数无限）
4. 点 **Create repository**

### 步骤 2：上传 `D:\gt5-ci` 里的内容

网页版最快：
1. 进入新仓库 → **Add file → Upload files**
2. 把 `D:\gt5-ci` 里的 **`.github` 文件夹、`drivers` 文件夹** 整个拖进去
3. 底部 **Commit changes**

> 注意：拖拽时要保证目录结构是 `.github/workflows/build-gki-vcam.yml`
> 和 `drivers/misc/vcam/...`（网页拖文件夹会保留层级；如果丢了，用下面的 git 方式）

git 方式（本机没装 git 也能用 WSL 里那个）：
```bash
cd /mnt/d/gt5-ci
git init && git add -A && git commit -m "gki + vcam"
git branch -M main
git remote add origin https://github.com/<你的用户名>/gki-vcam.git
git push -u origin main
```

### 步骤 3：跑起来

1. 仓库页 → **Actions** 标签
2. 左侧选 **build-gki-vcam**
3. 右侧 **Run workflow** → 分支选 `main` → **Run workflow**
4. 等 10–20 分钟（第 8 步 `编译 Image` 最久）

跑完长这样：
```
✅ Checkout
✅ 依赖
✅ AOSP clang r450784d
✅ 拉 AOSP GKI 内核
✅ 集成 vcam 驱动
✅ 生成 Kconfig / Makefile / blob.S
✅ 配置（关 LTO/CFI）
✅ 编译 Image（-j4）
✅ 收集产物
✅ 上传 artifact
```

### 步骤 4：下载产物

1. 这次运行页面最下方 → **Artifacts** → `gki-vcam-image`
2. 下载得到 `gki-vcam-image.zip`
3. 解压到 `D:\GT5\out\`，里面是：
```
Image_private            ← 含 vcam 三驱动的内核镜像
Image_private.config     ← 这次的 .config（存档用）
```

## 三、我拿到 `Image_private` 后做什么（一条命令）

```powershell
python D:\1\pack_boot.py "C:\Users\tom\Desktop\boot.img" D:\GT5\out\Image_private D:\GT5\out
```
产出 `boot_private.img`，并打印四项自检：
```
size 与基底一致 | 内核段逐字节一致 | 载荷一致 | vbmeta digest 自洽
```

## 四、常见问题

| 现象 | 处理 |
|---|---|
| Actions 标签里没有 workflow | `.github/workflows/` 层级没传对；检查路径大小写 |
| 报 `No rule to make target 'vcam_deploy.o'` | 第 6 步的 `sed` 没执行成功 → 手动改 `Makefile` 里为 `vcam_deploy.o blob.o` |
| 编译到 `vmlinux` 被杀（Error 137） | 说明 LTO 没关掉 → 确认第 7 步 `grep CONFIG_LTO` 输出是 `CONFIG_LTO_NONE=y` |
| 提示 minutes 用尽 | 仓库改成 **Public**，Actions 分钟数不限 |
| 私有仓库 push 需要 token | GitHub → Settings → Developer settings → Personal access tokens（repo 权限） |

## 五、这个 workflow 的关键设计（为什么它在这台跑不出来）

```yaml
- 关掉 LTO：--disable LTO_CLANG_THIN --enable LTO_NONE
- 关掉 CFI：--disable CFI_CLANG      （CFI 依赖 LTO）
- 用 -j4：  4 核 16 GB 的安全上限
- 内核源码不放进仓库，action 里 clone（仓库仅 100 KB）
- 产物打进 workspace 再 upload（v4 不允许绝对路径）
```

## 六、跑完把 artifact 丢给我

放好 `D:\GT5\out\Image_private` 后说一声，我立刻：
1. `pack_boot.py` 打包 → `boot_private.img`（内核段替换、ramdisk 不动、vbmeta 重算）
2. 给你刷机命令 + 验收清单（`dmesg | grep vcam_deploy`、`ls /data/camera/self`、`vcamctl status`）
3. 附回滚方式（刷回原 boot.img）