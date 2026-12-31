# RenderScene S3 换机交接与 S4 接续路线

**2026-12-31 · T-001 · S3-01h v0.1-p3 · 阶段存档，未验收，默认关闭。**

开发已暂停。p3 已完成开发自检，尚待独立复验、正确性与过度设计两位评委的同版独立复评，以及用户验收。此存档不授权继续开发、默认启用或开工 S4。普通相机的整帧净收益仍未证明。

## 取回哪一版

引擎仓库分支为 `refractor`，基准为 S2 提交 `02c53b4f42795175e284e880face4f6c9d4f744e`。接收方应从交接回执取得本次存档的完整 SHA，对照远端 `self` 的 `refs/heads/refractor`，检出指定提交并核对父提交。后续分支可能前移，须按回执识别版本。

- 相对上述基准，累计 S3 共 **83 项**，含 24 项跟踪修改和 59 项新增，按用途分为 39 项生产与构建文件、44 项测试文件。另加本文，存档共 84 项。授权交接包的 `清单/S3-p3-83.csv` 给出原工作树字节数与 SHA256，核对检出内容时应区分 Git 行尾规范化。
- 相对 01h p2，p3 仅返修 9 项。脚本侧为 `InstanceTableStartup.cpp/.h`、`controlled-jsb/assemble.py`、`Bootstrap.h`、`Pilot.h`。图与剔除侧为 `ClientCameraSource.h`、`ClientGraph.h`、`NativeSceneCulling.cpp`、`NativeExecutor.cpp`。仅应用该增量会缺少此前 S3 的实现和测试。
- 测试在 `native/tests/render-instance-table/` 下，含 `s2_02a/InstanceTableStartupTests.cpp` 及 `s3_01a` 至 `s3_01g`。保留原始输入。构建缓存、机器依赖、原始运行数据和标准工程另行保管。

## 实现边界与阅读入口

以下路径相对 `native/cocos/`。

1. `core/Root.cpp` 更新场景，在 `BeforeRender` 后进入 `renderer/pipeline/custom/NativePipeline.cpp` 的 `NativePipeline::render`。受控 JS 构造原图，`beginSetup/endSetup` 和 `ClientGraph.h` 记录本轮消费者与资源身份。`NativeExecutor.cpp` 的 `executeRenderGraph` 仅领用一次，继续使用原图、原队列与实际节点。
2. `NativeSceneCulling.cpp` 的 `collectCullingQueries`、`CameraBatch::checkConsumers`、`runFrustumQueries` 和 `buildRenderQueues` 分别处理共享查询、全部消费者、视锥筛选和入队。试点限普通相机、非八叉树。Builtin 支持默认阶段、同一登记相机及场景、无阴影主方向光、空 UI 批次、主窗口颜色 STORE 和配套托管深度 DISCARD。保留 3/4/16 三个请求、方向光 UBO 和独立 DRAW_2D。实际 UI 批次等未准入组合沿用旧路。
3. `scene/instance-table/SceneInstances.cpp` 的 `sample` 从 `ScenePreparation::visitRead` 取得完整身份。`InstanceTable::readRows` 按块读状态、layer、visFlags 和世界包围盒，保留掩码的或关系及无节点、无盒规则。`CameraHandoff.h` 按原场景位置保存带代次的登记凭据或特殊项序号，包含隐藏项。读期结束后处理 LOD、天空盒和特殊项，解析身份后交回兼容 Model 队列。不得跨 JS 持票或靠旧行号复原身份。
4. 删中间项后按旧场景顺序合并，槽位复用须核新代次。同帧各查询独立检查，共享查询只建一次队，有效节点各自消费。若身份不匹配但原图、旧名单及资源安全，只重做该查询一次。失去所有权或资源失效时中止危险消费，已录前缀不补画、不重放。
5. `ClientCamera.h`、`ClientFlight.h` 和 `renderer/gfx-vulkan/` 下的 `VKClientFrame.h`、`VKCameraSubmit.h`、`VKQueue.cpp`、`VKDevice.cpp`、`VKSwapchain.cpp` 保护同步直连试点的取图、提交、等待和异常退役。记录实际槽、图像、提交及完成栅栏，区分持久上传与窗口命令。CPU 返回、帧号或呈现请求均不能单独证明 GPU 已完成。

## 构建、配对和关闭恢复

获得相应权限后，在隔离副本中操作。`native/CMakeLists.txt` 默认 `USE_RENDER_INSTANCE_TABLE=OFF`、`USE_S3_DIRECT_VULKAN=OFF`。前者控制 `CC_USE_RENDER_INSTANCE_TABLE`，后者限启用实例表的 Windows Vulkan 客户端，排除服务器。保留 `S2_P2_OBSERVE=0`。为每档使用独立构建目录和新进程，记录最终宏、产物及实际加载路径。

| 档位 | 配置与动作 | 判断依据 |
| --- | --- | --- |
| Off | 原产品、两个开关均关闭，无配对请求 | 旧筛选、旧队列、正常呈现 |
| Verify | 两开关 ON，配对 Verify 宿主和脚本 | 同输入双算，比较有序身份，只提交旧结果 |
| Candidate | 两开关 ON，配对 Candidate 宿主和脚本 | 仅在资格、所有消费者及资源检查通过后省旧扫，记录实际回退 |

配对工具在 `native/cocos/scene/instance-table/controlled-jsb/assemble.py`。该工具限定原 02a-4 冻结产品，不能直接套用任意 Creator 导出包。

1. 核实完整 `Resources`、`application.js`、对应引擎模块及匹配 `SIGNED` 的 `Game.cpp`、`ScriptEngine.cpp`、`Fixture.h`、`Pins.h`。材料不匹配则保持 Off，记录缺口，不重签或放宽校验。
2. 分别用 `python assemble.py prepare <原产品副本> <已核对的宿主源码目录> <新输出目录> Verify --client` 和同一流程的 `Candidate --client` 生成对应宿主源码与 `S3Pair.js`。用各自源码构建并配套放置脚本。此命令只装配输入，不构建整个游戏。
3. 使用独立审阅的产物清单执行 `python assemble.py verify <待启动产品目录> <映像文件名> <冻结清单>`。核对 EXE、DLL、资源和脚本。仅对该进程设置核验输出的 `S2_P2_PACKAGE`、`S3C_IMAGE_SHA256`，以及匹配编入档位的 `S2_MODE`。首脚本 `jsb-adapter/web-adapter.js` 和 Root 前一次决定，要求同主线程、同 VM。环境变量本身不能授予资格。
4. p2 曾漏检可写别名 A→B→A。p3 只允许经核验模块中原本就不可写且不可配置的自有数据槽 `globalThis.jsb` 和 `jsb.buildRenderPipeline` 获得候选资格。引擎保留原属性语义。没有证明时逐帧新建普通业务图，可信发布发生实际冲突时撤销受影响图和会话资格。标准 `cocos/root.jsb.ts` 使用普通赋值，可能始终退旧。禁止改业务属性或替换建图负载来制造命中。
5. 关闭恢复时退出受控进程，移除该次配对请求，重新启动独立 Off 产物。确认旧扫恢复、没有候选提交、绑定及窗口呈现正确，且可正常退出。不要在在途帧内换档。

## 已有证据和限制

以下为原机开发自检，受控 Windows 同步 Vulkan，RTX 5070，64×64 窗口。P02 使用 5000 个独立 Mesh，共享非实例化材质。三请求共享一个视锥，无独立灯光范围结果。表中旧扫与建队取自观察副本的实际调用，另有生产单元对照。

| P02 档位 | 旧扫 BRUTE | 候选结果提交 | 建队 FILL | 原序绘制 | 呈现 |
| --- | ---: | ---: | ---: | ---: | ---: |
| Off | 1 | 0 | 1 | 5000 | 1 |
| Verify | 1 | 0 | 1 | 5000 | 1 |
| Candidate | 0 | 1 | 1 | 5000 | 1 |

Verify 比较一次。末项错代时该查询完整回旧一次。P03 保留真实 `USE_INSTANCING` 合批旧路，三种可见比例分别为 1253/2503/5000 项、2/3/5 批、80192/160192/320000 字节上传，不能计入候选收益。

原 Wide 窗口读回全黑。补充 Color 在夹具中改为蓝色清屏和双面绘制，三档各有 256 个白色像素、3840 个背景像素。物体顺序和绑定另由逐项记录核对。原 TS 方法记录、受控 Native 图和完整标准工程属于不同层级。尚无匹配完整游戏包的实机结论，逐项日志、双算和像素读回也不能用于判断整帧净收益。

原机证据路径相对引擎工作区，原始文件不在本提交内，按获准渠道独立保管。

- p3 开发封存目录为 `build/T-001/S3-01h/p3/dev/20261231T064418185667Z/`。其中 `manifest.json` 的 SHA256 为 `b14e81ae5b89cd94242d8a9c6ec2b32c4decd1671fd5f87320dc7dbe91717dc0`。先看 `交付说明.md`、`复验入口.md`、`loads.csv`，按 `index.json` 查原始日志与构建命令。160 组开发用例中两个安装拒绝按预期退出 71，其余返回 0。
- p2 独立复验目录为 `build/T-001/S3-01h/p2/qa/20261231T060918101333Z/`。保留 `独立预期.md`、`复验说明.md`、`alias.csv`、`loads.csv` 与原始反例供对照。p2 结果不能代替 p3 复验。

## 新机恢复后的 S3 工作顺序

1. 先核对代码、依赖、工程与资料权限。取得同版干净检出、锁文件、Native external 和授权的 S1 标准工程独立副本。记录选用的 `assets/S1Perf.ts` 版本及摘要，历史冻结版和原机现用版有差异。只在副本重定向绝对输出路径，隔离引擎、标准工程、三档构建和新证据，保留原工程与历史基线。
2. 原环境参考为 Windows x64、Creator 3.8.8、VS 2022 C++ 与 Windows SDK、CMake 4.4.2、Node 18.20.4、npm 10.7.0。按锁核对 ccbuild、`scripts/native-pack-tool`、生成声明及 `native/external-config.json` 的 `v4.0.0-10`。自定义 TS 与 Native 指向同一检出及其 `native`。重新导出、生成并构建 Release x64，核对 Vulkan 设备、驱动、实际脚本和动态库。先跑 Off 的开窗、出图和退出。
3. 核对实际构建器与完整消费者。历史快照 `engine.json` 的 `custom-pipeline-builtin-scripts` 为 false，不能凭 `editor/assets/default_renderpipeline/builtin-pipeline.ts` 存在就认定它在运行。保留业务节点、主光、UI 和合批条件。逐档记录授权与退出原因、实际旧扫、候选提交、回退、建队、逐节点消费、IA、材质及局部描述符、矩阵、窗口像素和实际呈现。不得从 plan、复制量或缺失报告的零值推断命中。
4. 按 S3-01 普通相机、S3-02 双算与混合对象、S3-03 单路径成本与启用范围补齐 C01–C05 及相关性能矩阵。覆盖别名、隐藏项、槽位复用、同帧多查询、失效与关闭恢复。按 S1 预定预算在同机同负载重建对照，交错采样，分列准入、同步、筛选、回查、建队、提交、整帧 P50/P95 和内存。无命中、无显著收益或回归都应如实记录。
5. 新证据单独封存。开发与测试串行写入，独立 QA 后由两位评委针对同一版本分别复评，记录分歧与延期项，交用户决定 S3 验收和启用范围。

## S4 仅作接续路线

S3 验收、版本可复现且另获开工授权后，再依次推进以下事项。

- **S4-01** 选一个真实 Pass，列明 Model、SubModel、Mesh、材质变体、局部 UBO、矩阵、实例属性和描述符的归属、更新、共享、失效及 GPU 完成后退役责任。结合 ResourceGraph 推演无 Model 输入、最后取对象点和可安全回退的截止点。
- **S4-02** 让实例身份、子网格、Pass 和排序信息进入光源筛选与绘制队列，保留旧 Model 适配。
- **S4-03** 验证多 Pass、多相机、普通绘制与 Instancing 的逐实例绑定隔离、变体切换、扩容、销毁及透明顺序。
- **S4-04** 核对 TS、JSB、旧管线和显式绘制兼容，定义 Web 共用契约及样例。Web 移植与 GPU 剔除另行排期。
