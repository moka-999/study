/*
 * ===================================================================
 * W25Q256 Flash BSP — flash_if_t 实例
 * ===================================================================
 * write() 自动 Read-Modify-Write 保护扇区数据；相同内容不会重复擦写。
 * 注意：当前实现共用一个 4 KiB 缓冲，多任务访问时必须由上层串行化。
 * 用法: flash_if.init(&flash_if); flash_if.read(&flash_if, ...);
 * ===================================================================
 */
#ifndef __FLASH_BSP_H
#define __FLASH_BSP_H
#include "hal_if.h"
#include "voltage_cal_gain.h"

extern flash_if_t flash_if;

/** 创建唯一Flash事务锁，必须在调度前调用；0成功，失败不得创建Flash访问任务。 */
int flash_transaction_prepare(void);
/** 仅在启动阶段flash_if.init成功后，任务上下文获取事务锁并等待器件空闲；timeout_ms有限等待，0成功。 */
int flash_transaction_begin(uint32_t timeout_ms);
/** 仅由成功begin的任务调用；保护完整load/修改/save，不只是单次总线读写。 */
void flash_transaction_end(void);

/* 任务上下文读取/保存下次启动的 IPv4，octets 按网络顺序。
 * 返回 flash_layout.h 的状态值，0 表示成功；无 W25 时读为未配置、写为不支持。
 * 共用 FRU 事务锁，保存仅允许启动地址双副本，无需调用者再次加锁。 */
int board_boot_ip_load(uint8_t octets[4]);
int board_boot_ip_save(const uint8_t octets[4]);

/* 任务上下文读写三路万分比校准系数，与 FRU、IP 共用事务锁。bit0/1/2 为 VDD1/VDD2/VDDQ。
 * valid 的置位轨已确认，未确认轨使用 10000。返回 FLASH_STORE_OK 才更新输出。
 * 空器件/空记录读取为 NOT_FOUND；无 W25 时保存返回 UNSUPPORTED。 */
int board_voltage_cal_load(uint8_t *valid_mask, uint16_t gains[VOLTAGE_CAL_RAILS]);
int board_voltage_cal_save(uint8_t valid_mask, const uint16_t gains[VOLTAGE_CAL_RAILS]);

#endif
