#include "storage_buf.h"

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

#include "esp_log.h"
#include "esp_partition.h"     // Flash 分区读写擦除 4 个核心 API
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"   

static const char *TAG = "STORAGE_BUF";

/* 【自定义】环形存储区参数：先用前 64 个扇区 = 256 KB = 8192 条记录（够扛断网 4.5 小时，开机扫描 < 20ms） */
#define STORAGE_SECTOR_SIZE    4096U                                        //一页总字节
#define STORAGE_SECTOR_COUNT   64U                                          //页数
#define STORAGE_SLOT_SIZE      32U                                          //1行（槽）字节数
#define STORAGE_SLOTS_PER_SEC  (STORAGE_SECTOR_SIZE / STORAGE_SLOT_SIZE)   /* 128 槽/扇区（页） */
#define STORAGE_TOTAL_SLOTS    (STORAGE_SECTOR_COUNT * STORAGE_SLOTS_PER_SEC) /* 8192 槽 */

/* 【自定义】魔数 & NOR Flash 1->0 状态机 */
#define STORAGE_SLOT_MAGIC     0x5A5AA5A5UL
#define STORAGE_STATE_EMPTY    0xFFFFFFFFUL  /* 空白槽（全 1） */
#define STORAGE_STATE_VALID    0xFFFF0000UL  /* 有效待补发（1->0 写入） */
#define STORAGE_STATE_ACKED    0x00000000UL  /* 已收到 PUBACK 销账（再 1->0 覆写，不擦除！） */

/* 【自定义】真正写入 Flash 的 32 字节槽位结构（总长严格等于 32 字节，无填充空洞） */
typedef struct {
    uint32_t magic;        /* [0..3]   魔数 0x5A5AA5A5 */
    uint32_t seq;          /* [4..7]   单调递增序号 (1, 2, 3...) */
    uint32_t timestamp_s;  /* [8..11]  采样时的开机秒数 */
    uint16_t temperature;  /* [12..13] */
    uint16_t humidity;     /* [14..15] */
    uint16_t speed;        /* [16..17] */
    uint16_t crc16;        /* [18..19] 只校验前 18 字节，不含末尾 state！ */
    uint8_t  reserved[8];  /* [20..27] 预留扩展字节（未来加电压/电流不用改总长度！） */
    uint32_t state;        /* [28..31] 状态字（4字节对齐）：EMPTY -> VALID -> ACKED */
} storage_slot_t;

/* 【自定义】标准 CRC-16/MODBUS（跟你 modbus_master.c 里同一个算法） */
static uint16_t calc_crc16(const uint8_t *data, size_t len)
{
    uint16_t crc = 0xFFFF;
    for (size_t i = 0; i < len; i++) {
        crc ^= data[i];
        for (uint8_t j = 0; j < 8; j++) {
            if (crc & 0x0001) {
                crc = (crc >> 1) ^ 0xA001;
            } else {
                crc >>= 1;
            }
        }
    }
    return crc;
}

/* 【自定义】检查一个槽是不是完整合法记录（魔数 + 状态字 + CRC16 三道关，防断电残包） */
static bool slot_is_intact(const storage_slot_t *s)
{
    //魔数检验（帧头）
    if (s->magic != STORAGE_SLOT_MAGIC) {
        return false;
    }
    //状态字检验（帧尾）
    if (s->state != STORAGE_STATE_VALID && s->state != STORAGE_STATE_ACKED) {
        return false;
    }
    /* offsetof(storage_slot_t, crc16) = 18，自动算到 结构体子集crc16 之前所有字段的长度 */
    uint16_t calc = calc_crc16((const uint8_t *)s, offsetof(storage_slot_t, crc16));
    return (calc == s->crc16);
}
