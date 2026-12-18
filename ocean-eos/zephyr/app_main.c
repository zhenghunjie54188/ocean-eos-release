/*
 * app_main.c —— Zephyr 侧入口
 *
 * Zephyr 的启动流程会在内核初始化完成后调用 main()，签名是 int main(void)。
 * 一致性用例是给 PC 写的 int main(int argc, char **argv)（支持"从第 N 项开始跑"
 * 的单点复现），两者不能直接对接：
 *   - 直接链接：Zephyr 不传参数，argc 取到的是寄存器残留值，
 *     一旦 > 1 用例就整段跳过（T1 之前全部不跑），表现为"全绿但什么都没测"。
 *   - 所以 CMake 里把用例的 main 改名成 eos_osal_test_main，
 *     这里用确定的 argv 包一层。
 */

#include <stdio.h>

int eos_osal_test_main(int argc, char **argv);

int main(void)
{
    char *argv[] = { (char *)"eos_osal_test", NULL };

    int rc = eos_osal_test_main(1, argv);

    printf("\n[app] exit=%d\n", rc);
    fflush(stdout);
    return rc;
}
