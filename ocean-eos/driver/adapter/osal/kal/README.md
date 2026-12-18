# adapter/osal/kal —— KAL 后端（头文件内联，无 .c）

驱动侧薄壳在 KAL 后端下只是**纯转发**：`drv_mutex_lock` → `osal_mutex_lock`，如此而已。

V0.5 实测过把它写成 `drv_osal_kal.c` 的代价：8 个包装函数稳定增加约 200 B 固件 ——
而 ARM 的体积验收线是"重构前后 ≤64 B"。一行逻辑都没有的转发层，不值得占这个体积，
更不值得让"结构重排零成本"这条判据失真。

所以这一层做成**头文件内联**：定义在 `../include/drv_osal.h` 的
`#if defined(DRV_OSAL_BACKEND_KAL)` 段里，由 CMake 在选 kal 后端时打开该宏。
行为与 .c 版本完全一致（同一套错误码映射），区别只是没有独立 TU、没有调用开销。

取舍记录：D-V5-18（双后端）、V0.5 交付报告 §2.6。
