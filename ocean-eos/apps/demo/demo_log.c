/*
 * demo_log.c —— 把 log 组件接到 stdout 并启动
 *
 * 为什么单独一个文件：app_main.c 是"应用层样板"，它不该出现 backend 细节；
 * 日志后端（这里是 stdout，上板换成 UART）属于交付期选择，不是架构。
 *
 * 注册点选 FND_INIT_SERVICE、排在 fnd_boot_core 之后：
 * log_init() 会 fnd_task_spawn 一条 drain 线程，而任务管理是 core 服务建的，
 * 顺序反了就是"线程还没地方登记就先起线程"。
 */

#include <stddef.h>
#include <stdio.h>

#include "log.h"
#include "samgr.h"

static int stdout_sink(const char *buf, size_t len)
{
    size_t n = fwrite(buf, 1, len, stdout);
    fflush(stdout);
    return (int)n;
}

int demo_log_init(void)
{
    /* V0.9 D-7：log 组件已迁 AUTO 编排，由 fnd_boot_core 的 run_stage(SERVICE)
       在 SERVICE 阶段启动（on_start -> log_init(INFO)）。本钩子只接输出后端。 */
    if (samgr_get(SA_ID_LOGR) == NULL) return -1;
    log_set_sink(stdout_sink);
    return 0;
}
