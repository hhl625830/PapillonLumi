# 命名约定

## 目录

一律 **小写 + 下划线**，不加空格、不用连字符。2026-10-05 统一：

| 旧名 | 新名 |
| --- | --- |
| `papillon-wing/` | `papillon_wing/` |
| `Hardware/` | `papillon_hardware/` → `papillon_board/wing_hardware/` |
| `AI/` | `ai/` |
| `PROJECT.md`（根目录散落） | `docs/PROJECT.md` |
| `CHANGELOG.md`（根目录散落） | `docs/CHANGELOG.md` |
| `NEST PORTAL PROTOTYPE.png` | `docs/prototype/nest_portal_prototype.png` |

`papillon_hardware/` 走过两跳：2026-10-05 先由 `Hardware/` 改为 `papillon_hardware/`，
同日再并入 `papillon_board/wing_hardware/`。硬件不再有第二个顶层目录。
`Mechaniacl/` 这个拼写（`ai/Review/NamingConsistencyReview-2026-07-13.md` 的 P1 条目）
也在第二次迁移时一并修正为 `Mechanical/`。

根目录只留 `README.md` 与配置，其余文档归集到 `docs/`。

## 不可改的例外：`papillon-wing` 这个字符串

**仓库目录可以是 `papillon_wing/`，但「对外身份」仍然是 `papillon-wing`。** 这些名字已经烧出去、部署出去了，改名等于改网址：

- `CMakeLists.txt` 的 `project(papillon-wing)` → 决定**产物二进制名** `papillon-wing.bin`
- `scripts/build_v6_0_2.sh` → 找 `build_v6_0_2/papillon-wing.bin`
- `scripts/upload_to_cloud.sh` → 推到 `cloud://<env>/ota-firmware/papillon-wing-<vc>.bin`
- `ota_server/firmware_manifest.json` → `"product"`、`"binFileID"`，**已发布版本的冻结记录**
- `wechat_miniprogram/cloudfunctions/getFirmwareUrl/index.js` → 云端已部署路径约定

目录重命名那天差点一起改掉：只改了这三处并不会报错，**它会在下一次 OTA 时才炸**——设备按新名去云端取固件，云端只有旧名的对象，已经出货的设备就此失去升级能力，而本地怎么编译都是绿的。

### 自检

```sh
git grep -lI 'papillon-wing' -- . ':!docs' | sort
```

排除 `docs/` 是因为本文档自己要举这些名字当例子。**除 `docs/` 外必须正好是上面这 5 个文件**，多一个少了都不行。少了说明某个对外身份被误改；多了说明有人把普通路径写成了旧名。

这个数字要跟着清单走。2026-10-05 之前是 6 个：`V43.2_REVIEW.md` 因为正文引用了用户来稿的压缩包名 `papillon-wing431.zip` 而被计入，那批历史版本评审清掉后自然降到 5。

要真改这个身份，是另一件事：云端对象改名 + 云函数重部署 + 双轨并存过渡一个版本，**不是批量替换**。
