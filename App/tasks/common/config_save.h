#ifndef CONFIG_SAVE_H
#define CONFIG_SAVE_H

/* 调度前建立队列保护锁，不访问 Flash。 */
void config_save_prepare(void);
/* 仅任务上下文；IP 和校准各自最多提交一个未完成请求。
 * 1 已排队，0 未接收。提交者持有输入直到回调返回；回调自行发布结果。 */
int config_save_submit(void (*save)(void));

#endif
