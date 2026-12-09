#!/bin/bash

# === SETUP VARIABLE ===
kernel_dir="${PWD}"
objdir="${kernel_dir}/out"
builddir="${kernel_dir}/build"
anykernel="${kernel_dir}/AnyKernel3"
CLANG_DIR="$HOME/zyc-clang"
CONFIG_FILE="vayu_defconfig"
TARGET_DEVICE="vayu"
KERNEL_NAME="Ki-kernel"
KERNEL_VERSION="v1.7"

# === ENVIRONMENT EXPORT ===
export ARCH="arm64"
export KBUILD_BUILD_USER="build-user"
export KBUILD_BUILD_HOST="build-host"
export PATH="$CLANG_DIR/bin:$PATH"
export CCACHE=$(command -v ccache)

# === COLOR CODES ===
NC='\033[0m'
RED='\033[0;31m'
LRD='\033[1;31m'
LGR='\033[1;32m'

# === BUILD TIMER ===
BUILD_START=0
BUILD_END=0

# === TOOLCHAIN CHECK ===
if ! [ -d "$CLANG_DIR" ]; then
    echo -e "${LRD}Toolchain not found in $CLANG_DIR!${NC}"
    exit 1
fi

# === CLEAN BUILD ===
if [ "${1:-}" = "clean" ]; then
    echo -e "${LGR}Cleaning previous build...${NC}"
    rm -rf "$objdir"
fi
mkdir -p "$objdir"

# === REGENERATE DEFCONFIG IF NEEDED ===
if [ "$VAYU_CONFIG_REGEN" = "true" ]; then
    echo -e "${LGR}Regenerating defconfig...${NC}"
    make ARCH=$ARCH O=$objdir vendor/sm8150-perf_defconfig \
        vendor/debugfs.config \
        vendor/xiaomi/sm8150-common.config \
        vendor/xiaomi/vayu.config
    cp "$objdir/.config" "arch/arm64/configs/${CONFIG_FILE}"
else
    echo -e "${RED}Not regenerating config${NC}"
fi

# === FUNCTION: Generate defconfig ===
make_defconfig() {
    local_version_date_str="-${KERNEL_NAME}-${KERNEL_VERSION}"
    sed -i "s/^CONFIG_LOCALVERSION=.*/CONFIG_LOCALVERSION=\"${local_version_date_str}\"/" "arch/arm64/configs/${CONFIG_FILE}"

    if [ ! -f "$objdir/.config" ] || [ "arch/arm64/configs/$CONFIG_FILE" -nt "$objdir/.config" ]; then
        echo -e "${LGR}Generating defconfig from $CONFIG_FILE...${NC}"
        make -s ARCH=$ARCH O=$objdir $CONFIG_FILE -j$(nproc)
        if [ $? -ne 0 ]; then
            echo -e "${LRD}Failed to generate defconfig${NC}"
            exit 1
        fi
    else
        echo -e "${LGR}Using existing defconfig in $objdir/.config${NC}"
    fi

    if [ -f "$objdir/.config" ]; then
        sed -i "s/^CONFIG_LOCALVERSION=.*/CONFIG_LOCALVERSION=\"${local_version_date_str}\"/" "$objdir/.config"
    fi
}


# === FUNCTION: Compile kernel ===
compile() {
    BUILD_START=$(date +%s)
    rm -f "$objdir/include/generated/compile.h" "$objdir/init/version.o"

    echo -e "${LGR}######### Compiling kernel #########${NC}"
    make -j$(nproc --all) \
        O="$objdir" \
        ARCH="arm64" \
        SUBARCH="arm64" \
        DTC_EXT="$(command -v dtc || true)" \
        CLANG_TRIPLE="aarch64-linux-gnu-" \
        CROSS_COMPILE="aarch64-linux-gnu-" \
        CROSS_COMPILE_ARM32="arm-linux-gnueabi-" \
        CROSS_COMPILE_COMPAT="arm-linux-gnueabi-" \
        LD="ld.lld" \
        AR="llvm-ar" \
        NM="llvm-nm" \
        STRIP="llvm-strip" \
        OBJCOPY="llvm-objcopy" \
        OBJDUMP="llvm-objdump" \
        READELF="llvm-readelf" \
        HOSTCC="clang" \
        HOSTCXX="clang++" \
        HOSTAR="llvm-ar" \
        HOSTLD="ld.lld" \
        LLVM=1 \
        LLVM_IAS=1 \
        CC="ccache clang" \
        ${1:-}

    if [ $? -ne 0 ]; then
        echo -e "${LRD}Kernel compilation failed!${NC}"
        exit 1
    fi

    BUILD_END=$(date +%s)
}

# === FUNCTION: Check output ===
completion() {
    local image="${objdir}/arch/arm64/boot/Image"
    local dtbo="${objdir}/arch/arm64/boot/dtbo.img"
    local dtb="${objdir}/arch/arm64/boot/dtb.img"

    if [[ -f "$image" && -f "$dtbo" ]]; then
        echo -e "${LGR}############################################"
        echo -e "${LGR}############# OkThisIsEpic!  ##############"
        echo -e "${LGR}############################################${NC}"
    else
        echo -e "${LRD}############################################"
        echo -e "${LRD}##         This Is Not Epic :'(           ##"
        echo -e "${LRD}############################################${NC}"
        exit 1
    fi

    echo -e "${LGR}Copying kernel files to AnyKernel3...${NC}"
    cp "$image" "$anykernel/"
    cp "$dtbo" "$anykernel/"
    [ -f "$dtb" ] && cp "$dtb" "$anykernel/"
}

# === FUNCTION: Show build time ===
show_build_time() {
    local duration=$((BUILD_END - BUILD_START))
    local hours=$((duration / 3600))
    local minutes=$(((duration % 3600) / 60))
    local seconds=$((duration % 60))

    echo -e "${LGR}############################################${NC}"
    echo -e "${LGR} Build Time : ${hours}h ${minutes}m ${seconds}s${NC}"
    echo -e "${LGR}############################################${NC}"
}

# === DETECT KSU / SUSFS VARIANT ===
detect_variant() {
    if grep -q "^CONFIG_KSU=y" "$objdir/.config"; then
        if grep -q "^CONFIG_KSU_SUSFS=y" "$objdir/.config"; then
            VARIANT_TAG="KSU+SUSFS"
        else
            VARIANT_TAG="KSU"
        fi
    else
        VARIANT_TAG="NOKSU"
    fi
}

# === PACK ANYKERNEL ZIP ===
pack_anykernel() {
    echo -e "${LGR}Packing AnyKernel3 ZIP...${NC}"

    cd "$anykernel"
    rm -f *.zip
    zip -r9 "kernel.zip" . -x "*.git*" "*README*" "*.md"
    cd "$kernel_dir"
}

# === AUTO RENAME ZIP ===
auto_rename_zip() {
    ZIP_ORI=$(ls "$anykernel"/*.zip | head -n 1)
    NEWZIP="${VARIANT_TAG}_Ki-kernel-Universal-${KERNEL_VERSION}_${TARGET_DEVICE}.zip"
    NEWZIP_SIMPLE="${VARIANT_TAG}_Ki-kernel-${KERNEL_VERSION}_${TARGET_DEVICE}.zip"

    mv "$ZIP_ORI" "$anykernel/$NEWZIP"
    cp -f "$anykernel/$NEWZIP" "$anykernel/$NEWZIP_SIMPLE"
    mkdir -p "$HOME/Unduhan"
    mkdir -p "$kernel_dir/release"
    cp -f "$anykernel/$NEWZIP" "$HOME/Unduhan/"
    cp -f "$anykernel/$NEWZIP" "$kernel_dir/release/"
    cp -f "$anykernel/$NEWZIP_SIMPLE" "$kernel_dir/release/" 2>/dev/null || true
    echo "============================================="
    echo "ZIP Selesai -> $anykernel/$NEWZIP"
    echo "Disalin ke  -> $HOME/Unduhan/$NEWZIP"
    echo "Disalin ke  -> $kernel_dir/release/$NEWZIP"
    echo "============================================="
}

# === BUILD EXECUTION ===
make_defconfig
compile
completion
show_build_time
detect_variant
pack_anykernel
auto_rename_zip

cd "$kernel_dir"
