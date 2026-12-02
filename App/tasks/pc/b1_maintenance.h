#ifndef B1_MAINTENANCE_H
#define B1_MAINTENANCE_H

/* 8890 独立维护通道。只有经唯一 TCP 业务任务准入的上传独占测试/电源设置。
 * 查询或试运行自检均不占用门禁。active 可在控制台临界区读取。 */
int b1_maintenance_active(void);
int b1_maintenance_admission_requested(void);
void b1_maintenance_decide(int idle);
void b1_maintenance_network_ready(void);
void b1_maintenance_business_ready(void);
int b1_maintenance_watchdog_can_feed(void);
void b1_maintenance_task(void *argument);
#endif
