/* Run network and console work in the original single TCP task context. */
#include "pc_session.h"
#include "pc_command.h"
#include "pc_command_response.h"
#include "pc_result_delivery.h"
#include "pc_power_reply.h"
#include "pc_test_service.h"
#include "test_execution.h"
#include "pc_site_control.h"
#include "handoff_mcu.h"
#include "console_test_commands.h"
#ifdef B1_MAINTENANCE
#include "b1_maintenance.h"
#include "handoff_rk.h"
#include "rk_task_control.h"
#include "pwr_ctrl.h"
#endif
#if defined(ENABLE_V2_POWER_SIMULATION) && ENABLE_V2_POWER_SIMULATION
#include "v2_power_sim.h"
#endif
#if defined(ENABLE_RK_GATEWAY_TEST) && ENABLE_RK_GATEWAY_TEST
#include "rk_gateway_test.h"
#endif

/* 停测、结束整轮或关站已接管OFF，原PC/调试电源命令不能再消费同一事件。 */
void pc_session_cancel_power_replies(void)
{
    pc_power_reply_cancel();
#if defined(B1_RK_UART)
    console_test_cancel_power();
#endif
}

void pc_dispatch_poll(void)
{
#if defined(B1_RK_UART)
#ifdef B1_MAINTENANCE
    /* 业务门禁在唯一 TCP 上下文交接；网络维护任务只持有获准的会话。 */
    if (b1_maintenance_admission_requested()) {
        int idle = !pc_site_maintenance_busy() && !pc_test_maintenance_busy() && !pc_power_reply_pending() &&
                   !pc_result_pending() && !console_test_power_pending() && !pc_power_service_busy() &&
                   !handoff_mcu_busy() && rk_task_handoff_idle() && !rk_task_set_pending() &&
                   pwr_ctrl_get_state() == PWR_CTRL_STATE_OFF;
        b1_maintenance_decide(idle);
    }
#endif

    if (console_test_take_stop()) pc_session_cancel_power_replies();
#endif
    pc_power_service_poll();
    pc_power_reply_drain_disconnected();
#if defined(B1_RK_UART)
    console_test_poll();
#endif
#if defined(ENABLE_V2_POWER_SIMULATION) && ENABLE_V2_POWER_SIMULATION
    v2_power_sim_poll();
#endif
    /* 断线时仍推进业务；能交付的测试结果留给 8888 的发送循环领取。 */
#if !defined(ENABLE_RK_GATEWAY_TEST) || !ENABLE_RK_GATEWAY_TEST
    (void)pc_test_service_poll(0U, NULL);
#endif
}

int pc_dispatch_next_response(uint32_t sequence, pc_dispatch_response_t *response)
{
    business_error_t error;
    uint16_t command = 0U;
    if (response && pc_site_take_reply(&error)) command = PC_COMMAND_SITE_ENABLE;
    else if (response) command = pc_power_reply_take(&error);
    if (command)
        return pc_command_reply(command, sequence, error ? "failed" : "completed", business_error_name(error), NULL,
                                response);
#if defined(ENABLE_RK_GATEWAY_TEST) && ENABLE_RK_GATEWAY_TEST
    /* 旧隔离镜像仍只有一个RK结果消费者，不能与正式业务同时抢队列。 */
    return rk_gateway_test_poll(sequence, response);
#else
    if (pc_result_pending()) return pc_result_replay(sequence, response);
    int ready = pc_test_service_poll(sequence, response);
    if (ready == PC_DISPATCH_RESPONSE_READY) pc_result_capture(response);
    return ready;
#endif
}

void pc_dispatch_response_sent(uint16_t command)
{
    pc_result_sent(command);
    if (command == PC_COMMAND_CHIP_INFO) pc_test_chip_info_sent();
    if (command == PC_COMMAND_SHMOO_RESULT) pc_test_shmoo_point_sent();
}

void pc_dispatch_disconnected(void)
{
    pc_result_disconnected();
    pc_power_reply_disconnect();
    pc_site_disconnected();
    pc_test_service_disconnected();
#if defined(ENABLE_RK_GATEWAY_TEST) && ENABLE_RK_GATEWAY_TEST
    rk_gateway_test_disconnect();
#endif
}
