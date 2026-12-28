#pragma once

#include <stddef.h>
#include <stdint.h>
#include "esp_err.h"   

#ifdef __cplusplus
extern "C" {
#endif

/* 【自定义】存入 Flash 的单条业务记录 */
typedef struct {
    uint32_t seq;          /* 递增序号（push 时内部自动分配，无需调用方填） */
    uint32_t timestamp_s;  /* 采样时的开机秒数（方便看出这条离线数据是什么时候采的） */
    uint16_t temperature;
    uint16_t humidity;
    uint16_t speed;
} storage_record_t;

/* 【自定义】初始化：找到分区表里的 "storage" 分区，开机扫描恢复读写位置与积压条数 */
esp_err_t storage_buf_init(void);

/* 【自定义】断网落盘：把 1 条记录追加写入 Flash（自动跨扇区擦除、满时覆盖最旧扇区） */
esp_err_t storage_buf_push(const storage_record_t *rec);

/* 【自定义】只读最早 1 条待补发记录（不标记删除！等 MQTT 真正收到 PUBACK 后再调 ack）
 * 若当前没有积压记录，返回 ESP_ERR_NOT_FOUND
 */
esp_err_t storage_buf_peek(storage_record_t *out_rec);

/* 【自定义】确认已送达：把 peek 出来的那条最早记录的 state 翻成 0x00000000（掉电不丢） */
esp_err_t storage_buf_ack(void);

/* 【自定义】查询当前 Flash 中还积压着多少条未补发记录 */
size_t storage_buf_pending_count(void);

#ifdef __cplusplus
}
#endif