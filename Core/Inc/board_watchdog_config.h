#ifndef BOARD_WATCHDOG_CONFIG_H
#define BOARD_WATCHDOG_CONFIG_H

/* 0：App 验板时不主动开启 IWDG，Boot 仍可在新镜像试运行时开启；
 * 1：App 每次启动都开启 IWDG。网络维护构建始终保留四任务存活监督。
 * 修改后须重新编译并烧录。仅适用于IWDG由软件启动的Option Bytes配置；
 * 不能停止旧固件已经启动的看门狗，也不能替代下载期间的调试冻结。 */
#ifndef BOARD_IWDG_ENABLE
#define BOARD_IWDG_ENABLE 0U
#endif

#if BOARD_IWDG_ENABLE != 0U && BOARD_IWDG_ENABLE != 1U
#error "BOARD_IWDG_ENABLE只能为0或1"
#endif

#endif
