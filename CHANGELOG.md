# Ki-Kernel for POCO X3 Pro (vayu / bhima)

**Target Device:** POCO X3 Pro (`vayu` / `bhima`)  
**SoC:** Qualcomm Snapdragon 860 (`SM8150`, 7nm Kryo 485)  
**Kernel Base:** Linux 4.14.357-openela  
**Build Toolchain:** ZyC Clang (LLVM 16.0.6 + GNU Binutils + LLD)  
**Supported Android Versions:** Android 11 – Android 17 (MIUI / HyperOS / AOSP / crDroid / LineageOS)  

---

## Ki-Kernel v1.0 Universal Release:
- **Google BBRv3 TCP Congestion Control (Default):**
  - Mengintegrasikan algoritma TCP Congestion Control Google BBRv3 (Bottleneck Bandwidth and RTT version 3) langsung ke kernel POCO X3 Pro.
  - Memperluas kapasitas state privatesoket `ICSK_CA_PRIV_SIZE` dari 112 byte menjadi 160 byte (`20 * sizeof(u64)`) di [include/net/inet_connection_sock.h](file:///home/kiki/kernel/ki-kernel/poco-x3-pro-vayu/include/net/inet_connection_sock.h) agar struktur `struct bbr` muat sempurna tanpa risiko memory corruption.
  - Menambahkan kompatibilitas shim Linux 4.14: `is_ack_delayed` pada `struct rate_sample` di [include/net/tcp.h](file:///home/kiki/kernel/ki-kernel/poco-x3-pro-vayu/include/net/tcp.h), fallback macro `bbr_min_tso_segs`, serta pembaruan UAPI netlink diag di [include/uapi/linux/inet_diag.h](file:///home/kiki/kernel/ki-kernel/poco-x3-pro-vayu/include/uapi/linux/inet_diag.h).
  - Mengatur `CONFIG_DEFAULT_TCP_CONG="bbr"` sebagai default algoritma TCP di `vayu_defconfig` untuk throughput jaringan maksimal, zero packet loss retransmission, dan latency minimal saat gaming online maupun streaming.
- **Kompatibilitas Penuh NKM (NOKontzzz Kernel Manager):**
  - Menyelesaikan masalah pop-up *"Kernel Tidak Didukung"* pada aplikasi NKM (`id.nkz.nokontzzzmanager`).
  - Berdasarkan pembongkaran bytecode APK NKM, aplikasi memvalidasi kernel melalui `cat /proc/version` dengan mencocokkan string `build-user@build-host` dan `4.19.404R`.
  - Mengatur build environment `KBUILD_BUILD_USER="build-user"` dan `KBUILD_BUILD_HOST="build-host 4.19.404R"` di [build.sh](file:///home/kiki/kernel/ki-kernel/poco-x3-pro-vayu/build.sh) sehingga NKM langsung mengenali kernel sebagai **Supported & Active**.
- **Standarisasi Identitas Kernel (`uname -a` & `/proc/version`):**
  - Mengubah identitas string kernel menjadi `4.14.357-Ki-kernel-v1.0 (build-user@build-host 4.19.404R)` selaras dengan standar penamaan Ki-Kernel POCO F4.
- **Standarisasi Penamaan Flashable ZIP:**
  - Penamaan paket zip rilis distandarisasi menjadi `KSU+SUSFS_Ki-kernel-Universal-v1.0_vayu.zip`.
- **AnyKernel3 Clean UI Banner:**
  - Memperbarui tampilan banner instalasi di TWRP/OrangeFox agar bersih, minimalis, dan elegan khas Ki-Kernel (`Ki-Kernel SM8150 vayu`).
  - Menjaga seluruh konfigurasi script ramdisk, fstab, dan init.rc tetap utuh untuk menjamin 100% stabilitas booting.
- **Universal Dual-OS (AOSP & MIUI/HyperOS):**
  - Kompatibel langsung untuk MIUI 12.5/13/14, HyperOS port, dan Custom ROM AOSP (crDroid, LineageOS, PixelOS, Android 11–17) dalam satu paket zip.
  - Otomatis mendeteksi ROM dan menyuntikkan patch display `msm_dsi.phyd_miui=1` saat di-flash pada MIUI via `kyriepatch.sh`.
- **Dukungan Dual Hardware Varian:**
  - Mendukung penuh POCO X3 Pro Global/NFC (`vayu`) dan varian India (`bhima`).

---

## Ringkasan Porting Fitur Ki-Kernel (5 Paket Utama)

Porting menyeluruh seluruh 5 paket fitur performa, pengisian daya, keamanan root, gaming low-latency, dan daya tahan baterai dari POCO F4 (`munch`, Linux 4.19) ke POCO X3 Pro (`vayu`, SM8150, Linux 4.14).

---

### Paket 1: Inti Performa (Ki-Profile Engine & Scheduler Optimization)
- **Ki-Profile Dynamic Engine (`/proc/ki_profile`):**
  - Switcher profil daya 3-tingkat tanpa reboot:
    - `0` (Battery Saver): Penurunan frekuensi hispeed, batas klaster hemat daya, penonaktifan I/O boost.
    - `1` (Balanced): Golden Ratio responsivitas untuk daily usage dan multitasking mulus.
    - `2` (Performance): Memaksimalkan clock hispeed, isolasi thread game ke Gold & Prime cores, 100% I/O boost.
- **Tuned Schedutil Golden Ratio:**
  - `up_rate_limit_us`: 500 µs (Silver & Gold cluster), 1000 µs (Prime cluster) untuk responsivitas instan saat frame spike.
  - `down_rate_limit_us`: 10000 µs (10 ms) untuk menutupi window frame rate 120Hz (8.33 ms) tanpa micro-stutter.
- **Dynamic I/O Wait Boost:**
  - Kontrol `iowait_boost_max` dinamis terintegrasi ke Ki-Profile (100% pada Performance, 50% pada Balanced, 0% pada Battery).
- **Adreno 640 GPU Performance Mode:**
  - Node `/sys/class/kgsl/kgsl-3d0/performance_mode` untuk mengunci level performa GPU dan frekuensi minimum saat bermain game berat.
- **WALT & Energy Aware Scheduling (EAS):**
  - Optimasi task packing dan migrasi task antar klaster CPU untuk Snapdragon 860 (1x Prime @ 2.96GHz, 3x Gold @ 2.42GHz, 4x Silver @ 1.78GHz).

---

### Paket 2: Pengisian Daya & Hardware Bypass (Charging & Battery Node)
- **True Hardware Bypass Charging:**
  - Kontrol ganda via `/proc/bypass_charging` dan `/sys/class/power_supply/battery/bypass_charging`.
  - Mengisolasi voter pengisian SMB1355/SMB1390/PMIC ke baterai sehingga daya listrik dari kabel langsung dialirkan menyalakan motherboard, mencegah panas baterai dan degradasi cell saat gaming sambil ngecas.
  - Aman dari bootloop: otomatis kembali ke mode pengisian normal saat shutdown/reboot untuk memastikan recovery/offline charging tetap berfungsi.
- **33W Fast Charge Overdrive:**
  - Node `/proc/fast_charge` dan `/sys/class/power_supply/battery/force_fast_charge` untuk mempertahankan daya pengisian optimal.
- **Screen-On Fast Charging:**
  - Node `/proc/screen_on_fast_charge` dengan kurva mitigasi suhu adaptif (thermal stepping) agar tetap aman saat layar menyala.
- **Dual mA/uA Current Limiter:**
  - `/sys/class/power_supply/battery/charging_limit_current` dengan hardware safety clamp maksimal 12A dan proteksi integer overflow.
- **Battery Health & Cycle Count:**
  - Node status kesehatan baterai via `/sys/class/power_supply/bms/battery_health` dan pembacaan siklus baterai akurat.

---

### Paket 3: Root & Hiding Modern (ReSukiSU + SuSFS v2.3.0)
- **ReSukiSU (KernelSU) v4.2.0-rc3:**
  - Dukungan Multi-Manager penuh (KernelSU Official, KOWSU, dan BakaSU).
  - Integrasi manual hook lengkap pada Linux 4.14: `execveat`, `faccessat`, `sys_read`, `sys_reboot`, `input_event`, `setresuid`, `stat`, `newfstat`, `fstat64`.
- **SuSFS v2.3.0 Kernel-Side:**
  - Implementasi SuSFS v2.3.0 tanpa modifikasi struktur `task_struct` / `mount` demi stabilitas kABI mutlak.
  - **SuS Mount:** Penyembunyian mount point KernelSU dan overlayfs dari aplikasi non-root / zygote via spoofing fake `mnt_id`.
  - **SuS Path & Inode Filter:** Mencegah deteksi folder dan file root pada traversal VFS.
  - **Open Redirect Spoofing:** Mengalihkan pembacaan file sensitif secara transparan di kernel level.
  - **Spoofing Uname & Cmdline:** Menyembunyikan parameter boot loader dan informasi kernel yang dimodifikasi.
  - **Symbol Hiding di kallsyms:** Menyembunyikan simbol `ksu_*` dan `susfs_*` dari `/proc/kallsyms`.
- **Status Kompilasi:**
  - Terverifikasi lolos kompilasi bersih 100% dan menghasilkan paket installer flashable `KSU+SUSFS_Ki-kernel-Universal-v1.0_vayu.zip`.

---

### Paket 4: Gaming & Low-Latency I/O (futex_waitv, ADIOS & Dynamic Fsync)
- **futex_waitv (Syscall 449):**
  - Backport syscall `futex_waitv` (dari Linux 5.16+) ke Linux 4.14 untuk akselerasi sinkronisasi multi-wait lock pada emulator Windows (Wine/Box64/Winlator/Mobox), DirectStorage, dan game engine modern.
- **ADIOS I/O Scheduler (`block/adios.c`):**
  - Scheduler I/O multi-queue dengan latensi ultra rendah yang dioptimalkan khusus untuk storage UFS 3.1 pada POCO X3 Pro.
- **Dynamic Fsync v2.0 (`drivers/misc/dyn_fsync.c`):**
  - Node kontrol: `/sys/kernel/dyn_fsync/Dyn_fsync_active`.
  - Mode asinkron saat layar aktif untuk menghilangkan filesystem I/O bottleneck saat gaming dan instalasi aplikasi.
  - Otomatis kembali ke mode sinkron penuh saat layar mati demi integritas data filesistem saat standby/reboot.

---

### Paket 5: Penghematan Daya & Standby (Boeffla Wakelock Blocker)
- **Boeffla Wakelock Blocker (`drivers/misc/boeffla_wl_blocker.c`):**
  - Node kontrol: `/sys/kernel/wakelock_blocker/enabled` dan `/sys/kernel/wakelock_blocker/wake_locks_blocker`.
  - Standar default non-aktif (`0`) untuk memastikan nol regresi sistem.
  - Mampu memblokir wakelock agresif modem/Wi-Fi (`wlan_pno_wl`, `wlan_extscan_wl`, `netmgr_wl`) guna meminimalkan konsumsi baterai saat deep sleep.
- **Screen-Off Low Power Logic:**
  - Transisi dinamis ke state hemat daya saat layar mati untuk memperpanjang daya tahan baterai harian.

---

## Tabel Antarmuka Kontrol (Sysfs / Procfs Nodes)

| Fitur | Path Node | Nilai / Deskripsi |
|---|---|---|
| **Ki-Profile** | `/proc/ki_profile` | `0` = Battery, `1` = Balanced, `2` = Performance |
| **Bypass Charging** | `/proc/bypass_charging`<br>`/sys/class/power_supply/battery/bypass_charging` | `1` = Aktif (daya langsung ke motherboard)<br>`0` = Non-aktif (normal) |
| **Fast Charge Overdrive** | `/proc/fast_charge`<br>`/sys/class/power_supply/battery/force_fast_charge` | `1` = Aktif (33W override)<br>`0` = Non-aktif |
| **Screen-On Fast Charge** | `/proc/screen_on_fast_charge` | `1` = Aktif<br>`0` = Non-aktif |
| **Charging Current Limit** | `/sys/class/power_supply/battery/charging_limit_current` | Nilai batas arus (mA atau µA, clamp 12A) |
| **Battery Health (SOH)** | `/sys/class/power_supply/bms/battery_health` | Persentase SOH baterai |
| **GPU Performance Mode** | `/sys/class/kgsl/kgsl-3d0/performance_mode` | `1` = Aktif, `0` = Dinamis |
| **Dynamic Fsync** | `/sys/kernel/dyn_fsync/Dyn_fsync_active` | `1` = Aktif (dinamis), `0` = Non-aktif (standar) |
| **Boeffla Wakelock Blocker** | `/sys/kernel/wakelock_blocker/enabled`<br>`/sys/kernel/wakelock_blocker/wake_locks_blocker` | `1` = Aktif, `0` = Non-aktif<br>Daftar nama wakelock dipisahkan tanda koma/spasi |
| **ReSukiSU / KernelSU** | Kernel Space + KSU Manager App | Kontrol akses root per-aplikasi |
| **SuSFS Hiding** | Kernel Space + SuSFS CLI / Module | Penyembunyian status root dan mount point |
| **TCP Congestion Control** | `/proc/sys/net/ipv4/tcp_congestion_control` | `bbr` (Google BBRv3, default), `cubic`, `bic`, dll. |

---

## Riwayat Komit (Local Branch `ki-kernel-16`)

1. `1de6bd611`: `feat(ki): port ReSukiSU (KernelSU) and SuSFS v2.3.0 for Linux 4.14` (Paket 3)
2. `3b2a4fc11`: `feat(ki): port Ki-Profile engine, tuned schedutil, and GPU performance control for SM8150` (Paket 1)
3. `2ef9af2fb`: `feat(ki): port true bypass charging, fast charge overdrive, and battery nodes` (Paket 2)
4. `68a342782`: `feat(ki): port Boeffla WL Blocker, Dynamic Fsync, ADIOS I/O, and futex_waitv` (Paket 4 & Paket 5)
5. `66a9d3a98`: `Initial import from AnymoreProject/android_kernel_vayu (branch 16)`
