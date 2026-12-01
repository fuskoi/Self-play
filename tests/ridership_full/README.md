# 整机 `app_main` 备份

根目录 `main/app_main.c` 若切到 `APP_RUN_TOF_PROBE=1` 只跑双 ToF，  
本目录保存**整机启动入口**副本，方便对照。

恢复整机（推荐）：

1. 打开 `main/include/board_pins.h`
2. 设 `#define APP_RUN_TOF_PROBE 0`
3. 根目录 `idf.py build flash monitor`

不必把本文件拷回 `main/`（`app_main.c` 里仍保留整机分支）。
