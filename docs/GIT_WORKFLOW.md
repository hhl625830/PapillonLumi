# PAPILLON Git 工作流

一个仓库，四条定型支线 + 一条集成主线。板子、固件、小程序各自往前走，只有真正需要合在一起时才回主线。

## 支线与归属

| 支线 | 内容 | 归属路径 |
| --- | --- | --- |
| `main` | **集成主线**，不直接开发 | 根目录下所有共享文件、`docs/`、跨端协议文档 |
| `fw/nest` | Nest 控制终端固件（ESP32-S3 + LVGL 9） | `papillon_nest/` |
| `fw/wing` | 蝴蝶外设固件（ESP32-C3） | `papillon_wing/` |
| `app/wechat` | 微信小程序（BLE 控制） | `wechat_miniprogram/` |
| `hw/board` | 板卡/结构/硬件资料 | `papillon_board/`（`wing_hardware/` + `papillon_power/`） |

归属由 `.githooks/branch_scopes.conf` 定义，并由 `pre-commit` **硬拦截**：在支线上提交越界内容会直接失败并列出越界文件。主线不在表里，因此不受限（它本来就负责收 OCT 各方结果）。

每条支线在 git 里也写了一句说明，忘了哪条是干什么的就查：

```sh
git config branch.fw/nest.description
git branch --format='%(refname:short)  %(contents:subject)'  --list 'fw/*' 'app/*' 'hw/*'
```

目录与文件的命名规则：目录一律小写 + 下划线（`papillon_wing/`）。内部路径跟着改名走没问题，但**对外身份不能改** —— 产物二进制名 → 云端对象名 → 已部署云函数返回给设备的 URL → 出货设备的 OTA 是同一条链，链上改了名，本地编译全绿，故障只在下一次 OTA 才暴露，且已在现场的设备就此失去升级能力。以下自检必须正好命中 5 个文件（排除 `docs/` 是因为文档自己要举这个字符串当例子）：

```sh
git grep -lI 'papillon-wing' -- . ':!docs'
```

启用钩子（新克隆后执行一次）：

```sh
git config core.hooksPath .githooks
```

## 日常节奏

```sh
# 在对应工作目录里干活（见下方 worktree）
cd ~/Documents/PapillonLumi.worktrees/fw-nest
git switch fw/nest
# ...改代码 → 跑宿主测试 → 构建 → 提交...
git commit -m "fix(rhythm): ..."

# 回到主线做集成
cd ~/Documents/PapillonLumi
git switch main
git merge --no-ff fw/nest -m "merge: nest r69 ..."
```

规则：

1. **主线不做开发提交**——主线只收 merge。主线上的直接提交会让四条支线的分叉点各不相同。
2. **一律 `--no-ff`**。三个方向各自的第一人称历史要留在图上，回滚时能整段摘掉。
3. **跨端的东西先落到主线**，再 `git merge main` 到各支线。典型是 BLE 协议与 pin 定义：`fw/nest`、`fw/wing`、`app/wechat` 三者必须同频，改在其中任何一条支线上都会让另外两条失同步。
4. **支线之间不互相 merge**。需要联动时经主线，避免两两之间形成私下依赖。

## 版本管理

固件版本号写在代码里（`version_code` / `build`），发布时在支线打标签，主线只做集成不重复打：

```sh
git switch fw/nest
git tag -a nest-r69-b76 -m "Nest OTA r69 / build 76"
```

小程序提审、板卡打样同理，前缀 `mp-` / `board-`。

## 并行工作目录（worktree）

三条支线同时开工会撞车的地方主要是 `build/`：切换分支后 ESP-IDF 会整案重编，几分钟到十几分钟。因此每条支线配一个独立目录，各自保留自己的 `build/` 缓存（`**/build/` 已被忽略，不会互相污染）：

```sh
git worktree add ../PapillonLumi.worktrees/fw-nest         fw/nest
git worktree add ../PapillonLumi.worktrees/fw-wing         fw/wing
git worktree add ../PapillonLumi.worktrees/app-wechat      app/wechat
git worktree add ../PapillonLumi.worktrees/hw-board        hw/board
```

主目录 `~/Documents/PapillonLumi` 保持 `main`，只做集成与 review。
`.githooks/` 是受管文件，每个 worktree 里都有一份，所以 `core.hooksPath` 的相对路径在四个目录里都成立。

## 自检

```sh
git ls-files --others --exclude-standard | wc -l   # 未跟踪文件，失控越久越贵
find .git/objects -name 'tmp_obj_*' | wc -l        # 必须是 0（2026-10-05 事故，曾堆到 18.5 GB）
```
