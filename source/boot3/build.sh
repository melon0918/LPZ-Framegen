#!/bin/sh
S="${PS5_PAYLOAD_SDK:?set PS5_PAYLOAD_SDK to your ps5-payload-sdk folder}"
export PATH="$S/win:$PATH"
clang --sysroot="$S" -target x86_64-sie-ps5 -isysroot "$S" -isystem "$S/target/include" -L "$S/target/lib" -L "$S/target/user/homebrew/lib" -fno-stack-protector -fno-plt -femulated-tls -Wall -O2 -o menoli_boot3.elf main.c -lc -lkernel_web -lSceLibcInternal -lSceNet -lSceNotification -lSceRegMgr
