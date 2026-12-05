#ifndef PC_SITE_CONTROL_H
#define PC_SITE_CONTROL_H

#include "test_types.h"
#include "business_error.h"

/* 以下接口均由同一个TCP任务调用；站点配置在RAM中跨连接保留。 */
int pc_site_enabled(void);
/* 站点关闭或开启且收尾完成均可维护；转换中及待交付终态需等原业务完成。 */
int pc_site_maintenance_busy(void);

/* 提交完整且已解析的010C。返回业务结果码；deferred=1时待下电后还有终态应答。 */
business_error_t pc_site_configure(const pc_site_config_t *config, int *deferred);

/* 停止服务确认真实OFF且队列和串口已清理，或给出业务错误码后，结算等候的010C。 */
void pc_site_stop_finished(business_error_t error);
/* 原连接按受理顺序领取终态。返回1时error为BUSINESS_OK表示成功，否则为业务错误码。 */
int pc_site_take_reply(business_error_t *error);
/* 断线只丢弃应答归属；已受理的最后一份开关配置仍等待物理下电后生效。 */
void pc_site_disconnected(void);

#endif
