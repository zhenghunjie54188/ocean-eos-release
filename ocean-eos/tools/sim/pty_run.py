#!/usr/bin/env python3
# -*- coding: utf-8 -*-
"""
pty_run.py —— 在伪终端里跑一条命令，把子进程输出实时写文件，超时强杀。

为什么不用 util-linux 的 script：
  script 在子进程退出后要等 pty master 读到 EIO 才返回，某些环境中这一步永远不返回；
  父进程于是卡在 script() 这一行，后续读文件/判定的代码根本不执行。
  VM 上实测过两轮：日志里只剩脚本自己的 echo，UART 文件压根没生成 —— 看起来像
  "Renode 没启动"，其实是包装层把自己挂死了。

  这里用 pty.fork()：子进程拿到一个真正的 pty（Renode 的 --console 就认这个），
  父进程从 fd 直接 read，每读到一块立刻 write + flush 到文件。
  超时用 SIGKILL（Renode/.NET 不响应 SIGTERM），文件里 flush 过的内容不受影响。

为什么 Renode 需要 pty：
  `--console` 在 stdout 非 TTY 时会加载完 monitor.py 就停住，脚本不执行
  （实测日志只剩一行 INFO，没有 System bus created）。pty 是为了让它以为自己
  是交互终端。

用法：
  python3 tools/sim/pty_run.py <超时秒> <输出文件> <命令> [参数...]

退出码：0 = 子进程正常结束；124 = 超时被强杀；其它 = 子进程退出码
"""

from __future__ import annotations

import os
import signal
import sys
import time


def main() -> int:
    # pty / select 只在 POSIX 有；放在这里 import，Windows 上仅本脚本不可用，
    # 而不是 import 阶段就炸（那会让 py_compile 与静态检查都看不出真实问题）。
    try:
        import pty
        import select
    except ImportError:
        print("pty_run: 本工具只在 POSIX（Linux/macOS）上可用", file=sys.stderr)
        return 2

    if len(sys.argv) < 4:
        print("用法: pty_run.py <超时秒> <输出文件> <命令> [参数...]", file=sys.stderr)
        return 2

    timeout = float(sys.argv[1])
    out_path = sys.argv[2]
    cmd = sys.argv[3:]

    pid, fd = pty.fork()
    if pid == 0:                      # 子进程：换成目标命令，绝不能再往下走
        try:
            os.execvp(cmd[0], cmd)
        except OSError as e:
            print(f"pty_run: execvp {cmd[0]} 失败: {e}", file=sys.stderr)
        os._exit(127)

    t0 = time.time()
    killed = False

    # buffering=0：每 write 立刻落到文件。父进程若被外部杀掉，已产生的输出不会丢。
    with open(out_path, "wb", buffering=0) as f:
        while True:
            if time.time() - t0 > timeout:
                try:
                    os.kill(pid, signal.SIGKILL)
                except OSError:
                    pass
                killed = True
                break
            try:
                r, _, _ = select.select([fd], [], [], 0.3)
            except InterruptedError:
                continue
            if not r:
                # 子进程可能已退出但还没被回收；用 waitpid WNOHANG 探一下
                try:
                    done, _ = os.waitpid(pid, os.WNOHANG)
                except ChildProcessError:
                    break
                if done == pid:
                    # 收尾：把 pty 里残留的输出读干净
                    while True:
                        try:
                            data = os.read(fd, 4096)
                        except OSError:
                            break
                        if not data:
                            break
                        f.write(data)
                    try:
                        os.close(fd)
                    except OSError:
                        pass
                    return 0
                continue
            try:
                data = os.read(fd, 4096)
            except OSError:
                break
            if not data:
                break
            f.write(data)

    try:
        os.kill(pid, signal.SIGKILL)
    except OSError:
        pass
    status = 0
    try:
        _, st = os.waitpid(pid, 0)
        status = os.waitstatus_to_exitcode(st) if hasattr(os, "waitstatus_to_exitcode") else 0
    except ChildProcessError:
        pass
    try:
        os.close(fd)
    except OSError:
        pass

    if killed:
        return 124
    return status if status >= 0 else 0


if __name__ == "__main__":
    sys.exit(main())
