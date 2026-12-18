#!/usr/bin/env bash
# setup_ubuntu.sh —— Ubuntu 22.04 一键安装 OCEAN_eOS 开发环境
#
# 依据 docs/architecture/11-Ubuntu环境搭建与仓库同步.md §2
#
# 装什么：
#   1. 构建工具      build-essential cmake ninja-build git
#   2. ARM 交叉工具链 gcc-arm-none-eabi binutils-arm-none-eabi libnewlib-arm-none-eabi
#                    （MVP 用 apt 的 10.3.1，够用；要换官方 13.2 只改 CMakePresets）
#   3. 烧写调试      openocd gdb-multiarch picocom usbutils
#   4. Python        python3 python3-pip + pyyaml（gen_board.py 用）
#   5. 权限          ST-Link udev 免 sudo；当前用户加入 dialout / plugdev
#   6. 自检          ~/bin/check_env.sh，逐项打印 ✅/❌
#
# 特性：
#   - 幂等：可重复执行，不会重复写 udev / bashrc
#   - 非交互：全自动，不需要按回车
#   - 失败即停：set -e，任何一步失败会指出是哪一步
#
# 用法：
#   chmod +x tools/setup_ubuntu.sh && ./tools/setup_ubuntu.sh
#   装完必须重新登录（组权限才生效），然后执行：source ~/.bashrc && check_env.sh
#
# 磁盘占用约 1 GB（见 11 号文档 §8）。

set -euo pipefail

C_OK="\033[32m✔\033[0m"
C_NO="\033[31m✘\033[0m"
C_STEP="\033[36m▶\033[0m"

step() { echo -e "\n${C_STEP} $*"; }
ok()   { echo -e "  ${C_OK} $*"; }
no()   { echo -e "  ${C_NO} $*"; }

# ─────────────────────────── 0. 前置检查 ───────────────────────────
step "0. 前置检查"

if [ ! -r /etc/os-release ]; then
    no "无法读取 /etc/os-release，非 Debian 系系统，请手工安装"
    exit 1
fi
. /etc/os-release
if [ "${ID:-}" != "ubuntu" ]; then
    no "当前系统为 ${PRETTY_NAME:-unknown}，本脚本仅验证过 Ubuntu 22.04"
    echo "    继续执行可能导致包名不对，5 秒内 Ctrl-C 可中止"
    sleep 5
fi
ok "系统：${PRETTY_NAME:-unknown}"

if ! command -v sudo >/dev/null 2>&1; then
    no "缺少 sudo"
    exit 1
fi
# 提前要一次密码，避免中途卡住
sudo -v
ok "sudo 可用"

SUDO="sudo"

# ─────────────────────────── 1. 系统包 ───────────────────────────
step "1. 安装系统包（约 900 MB，耗时取决于网络）"

$SUDO apt-get update -qq

PKGS=(
    build-essential
    git
    cmake
    ninja-build
    python3
    python3-pip
    gcc-arm-none-eabi
    binutils-arm-none-eabi
    libnewlib-arm-none-eabi
    gdb-multiarch
    openocd
    picocom
    usbutils
)

$SUDO env DEBIAN_FRONTEND=noninteractive apt-get install -y -qq "${PKGS[@]}"
ok "系统包安装完成：${#PKGS[@]} 个"

# ─────────────────────────── 2. ST-Link udev ───────────────────────────
step "2. 配置 ST-Link udev 规则（免 sudo）"

UDEV_FILE=/etc/udev/rules.d/99-stlink.rules
$SUDO tee "$UDEV_FILE" >/dev/null <<'EOF'
# ST-Link V2 / V2.1 / V3（OCEAN_eOS）
SUBSYSTEM=="usb", ATTRS{idVendor}=="0483", ATTRS{idProduct}=="3748", MODE="0666", GROUP="plugdev"
SUBSYSTEM=="usb", ATTRS{idVendor}=="0483", ATTRS{idProduct}=="374b", MODE="0666", GROUP="plugdev"
SUBSYSTEM=="usb", ATTRS{idVendor}=="0483", ATTRS{idProduct}=="374e", MODE="0666", GROUP="plugdev"
SUBSYSTEM=="usb", ATTRS{idVendor}=="0483", ATTRS{idProduct}=="374f", MODE="0666", GROUP="plugdev"
EOF
$SUDO udevadm control --reload-rules
$SUDO udevadm trigger
ok "已写入 $UDEV_FILE 并重载规则"

# ─────────────────────────── 3. 用户组 ───────────────────────────
step "3. 用户组（串口 / USB）"

CUR_USER="${SUDO_USER:-$USER}"
for g in dialout plugdev; do
    if id -nG "$CUR_USER" | tr ' ' '\n' | grep -qx "$g"; then
        ok "$CUR_USER 已在 $g 组"
    else
        $SUDO usermod -aG "$g" "$CUR_USER"
        ok "$CUR_USER 加入 $g 组（需重新登录生效）"
    fi
done

# ─────────────────────────── 4. Python 依赖 ───────────────────────────
step "4. Python 依赖（pyyaml）"

if python3 -c "import yaml" >/dev/null 2>&1; then
    ok "pyyaml 已安装"
else
    if ! python3 -m pip install --user --quiet pyyaml 2>/dev/null; then
        # Ubuntu 24.04 起有 PEP 668 限制
        python3 -m pip install --user --quiet --break-system-packages pyyaml \
            || { no "pyyaml 安装失败：gen_board.py 需要它，请手工 pip3 install pyyaml"; }
    fi
    python3 -c "import yaml" >/dev/null 2>&1 && ok "pyyaml 安装完成" || no "pyyaml 仍不可用"
fi

# ─────────────────────────── 5. 环境自检脚本 ───────────────────────────
step "5. 生成环境自检脚本 ~/bin/check_env.sh"

mkdir -p "$HOME/bin"

cat > "$HOME/bin/check_env.sh" <<'EOF'
#!/usr/bin/env bash
# 环境自检（由 setup_ubuntu.sh 生成，可重复执行）
pass=0; fail=0
chk() { # chk <名称> <命令...>
    local name="$1"; shift
    if out=$("$@" 2>&1 | head -1) && [ -n "$out" ]; then
        printf "  ✔ %-22s %s\n" "$name" "$out"; pass=$((pass+1))
    else
        printf "  ✘ %-22s 未安装或不可用\n" "$name"; fail=$((fail+1))
    fi
}

echo "=== 工具链 ==="
chk "arm-none-eabi-gcc" arm-none-eabi-gcc --version
chk "arm-none-eabi-size" arm-none-eabi-size --version
chk "gcc (native)" gcc --version
chk "cmake" cmake --version
chk "ninja" ninja --version
chk "python3" python3 --version
chk "git" git --version
chk "openocd" openocd --version
chk "gdb-multiarch" gdb-multiarch --version

echo "=== 版本下限 ==="
cv=$(cmake --version | head -1 | awk '{print $3}')
if [ "$(printf '%s\n3.20\n' "$cv" | sort -V | head -1)" = "3.20" ]; then
    echo "  ✔ cmake $cv >= 3.20"; pass=$((pass+1))
else
    echo "  ✘ cmake $cv < 3.20"; fail=$((fail+1))
fi

echo "=== Python 模块 ==="
if python3 -c "import yaml" 2>/dev/null; then
    echo "  ✔ pyyaml"; pass=$((pass+1))
else
    echo "  ✘ pyyaml（gen_board.py 需要）"; fail=$((fail+1))
fi

echo "=== 硬件（未插板子时 ✘ 属正常）==="
if lsusb 2>/dev/null | grep -q "0483:"; then
    lsusb | grep "0483:" | sed 's/^/  ✔ ST-Link: /'; pass=$((pass+1))
else
    echo "  ✘ ST-Link 未检测到（插上板子并直通 USB 后再看）"; fail=$((fail+1))
fi
if ls /dev/ttyACM* >/dev/null 2>&1; then
    echo "  ✔ 串口 $(ls /dev/ttyACM* | tr '\n' ' ')"; pass=$((pass+1))
else
    echo "  ✘ 无 /dev/ttyACM*（同上）"; fail=$((fail+1))
fi

echo "=== 权限 ==="
for g in dialout plugdev; do
    if id -nG | tr ' ' '\n' | grep -qx "$g"; then
        echo "  ✔ 当前用户在 $g 组"; pass=$((pass+1))
    else
        echo "  ✘ 当前用户不在 $g 组（重新登录后生效）"; fail=$((fail+1))
    fi
done

echo ""
if [ "$fail" -eq 0 ]; then
    echo "=== 环境就绪（$pass 项通过）==="
else
    echo "=== 有 $fail 项未通过（$pass 项通过）==="
    echo "    硬件相关的 ✘ 在未插板子时可忽略；工具链相关必须修，见 11 号文档 §6"
fi
EOF

chmod +x "$HOME/bin/check_env.sh"

# 把 ~/bin 加进 PATH（幂等）
if ! grep -qs 'HOME/bin' "$HOME/.bashrc"; then
    {
        echo ''
        echo '# OCEAN_eOS: 环境自检脚本'
        echo 'export PATH="$HOME/bin:$PATH"'
    } >> "$HOME/.bashrc"
    ok "已把 $HOME/bin 加入 PATH（写入 ~/.bashrc）"
else
    ok "PATH 已包含 $HOME/bin"
fi

# ─────────────────────────── 6. 结果 ───────────────────────────
echo ""
echo "──────────────────────────────────────────────"
echo " 安装完成。以下两步必须做："
echo ""
echo "   1) 重新登录（或执行 newgrp dialout），让组权限生效"
echo "   2) source ~/.bashrc && check_env.sh"
echo ""
echo " 然后回到仓库根执行："
echo "   bash tools/check_all.sh"
echo "──────────────────────────────────────────────"
