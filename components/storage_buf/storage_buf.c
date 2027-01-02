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

/* 环形存储区参数：先用前 64 个扇区 = 256 KB = 8192 条记录（够扛断网 4.5 小时，开机扫描 < 20ms） */
#define STORAGE_SECTOR_SIZE    4096U                                        //一页总字节
#define STORAGE_SECTOR_COUNT   64U                                          //页数
#define STORAGE_SLOT_SIZE      32U                                          //1行（槽）字节数
#define STORAGE_SLOTS_PER_SEC  (STORAGE_SECTOR_SIZE / STORAGE_SLOT_SIZE)   /* 128 槽/扇区（页） */
#define STORAGE_TOTAL_SLOTS    (STORAGE_SECTOR_COUNT * STORAGE_SLOTS_PER_SEC) /* 8192 槽 */

/* 魔数 & NOR Flash 1->0 状态机 */
#define STORAGE_SLOT_MAGIC     0x5A5AA5A5UL
#define STORAGE_STATE_EMPTY    0xFFFFFFFFUL  /* 空白槽（全 1） */
#define STORAGE_STATE_VALID    0xFFFF0000UL  /* 有效待补发（1->0 写入） */
#define STORAGE_STATE_ACKED    0x00000000UL  /* 已收到 PUBACK 销账（再 1->0 覆写，不擦除！） */

/* 真正写入 Flash 的 32 字节槽位结构（总长严格等于 32 字节，无填充空洞） */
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

/* 编译期铁律：如果改坏了字段导致不是 32 字节，直接编译报错拦住 */
_Static_assert(sizeof(storage_slot_t) == STORAGE_SLOT_SIZE, "storage_slot_t must be 32 bytes");

/* 】模块内部静态状态（全放 RAM 静态区，开机扫描时从 Flash 重建） */
static const esp_partition_t *s_part = NULL;            //flash 分区句柄指针
static SemaphoreHandle_t s_mutex = NULL;
static bool s_inited = false;                           //是否初始化完成

static size_t   s_write_slot  = 0;  /* 下一次 push 要写入的槽下标 (0..8191) */
static size_t   s_read_slot   = 0;  /* 最老一条待补发记录的槽下标 */
static uint32_t s_next_seq    = 1;  /* 下一次 push 分配的递增序号 */
static size_t   s_pending_cnt = 0;  /* 当前 Flash 里积压的待补发条数 */
/* 标准 CRC-16/MODBUS（跟你 modbus_master.c 里同一个算法） */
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

/* 检查一个槽是不是完整合法记录（魔数 + 状态字 + CRC16 三道关，防断电残包） */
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

/* -------------------------------------------------------------------------
 * 初始化：定位 storage 分区 + 建互斥锁 + 开机扫描恢复读写指针
 * ------------------------------------------------------------------------- */
esp_err_t storage_buf_init(void)
{
    if (s_inited) {
        return ESP_OK;
    }

    /*
    * 在分区表里按名字 "storage" 和子类型 0x40 找到分区 
    * 里面存着起始地址 s_part->address 和总大小 s_part->size
    */
    s_part = esp_partition_find_first(ESP_PARTITION_TYPE_DATA,
                                      (esp_partition_subtype_t)0x40,
                                      "storage");
    //判断是否找到分区
    if (s_part == NULL) {
        ESP_LOGE(TAG, "未找到 storage 分区！");
        return ESP_ERR_NOT_FOUND;
    }
    //判断分区大小是否够用
    if (s_part->size < STORAGE_SECTOR_COUNT * STORAGE_SECTOR_SIZE) {
        ESP_LOGE(TAG, "storage 分区空间不足！");
        return ESP_ERR_INVALID_SIZE;
    }

    /* 【FreeRTOS自带】创建互斥锁 */
    s_mutex = xSemaphoreCreateMutex();
    if (s_mutex == NULL) {
        return ESP_ERR_NO_MEM;
    }

    /*【堆区实战】从堆里临时借 4KB 缓冲一次读 1 个扇区（绝不放栈上防溢出），扫完立刻 free */
    storage_slot_t *sec_buf = (storage_slot_t *)malloc(STORAGE_SECTOR_SIZE);
    //判断堆区申请是否成功
    if (sec_buf == NULL) {
        vSemaphoreDelete(s_mutex);
        s_mutex = NULL;
        return ESP_ERR_NO_MEM;
    }
    /*
    *全盘有没有找到任何一条完整记录
    *最大的seq（发送序号）
    *最大的slot（写指针）
    */
    bool     has_any        = false;
    uint32_t max_seq        = 0;                
    size_t   max_slot       = 0;
    /*
    *全盘有没有找到任何一条补发记录
    *最小的seq（发送序号）
    *最小的slot（写指针）
    *欠账总数
    */
    bool     has_valid      = false;
    uint32_t min_valid_seq  = 0;
    size_t   min_valid_slot = 0;
    size_t   pending_cnt    = 0;

    /* 4. 扫描 64 个扇区，还原上次断电前的现场 */
    for (size_t sec = 0; sec < STORAGE_SECTOR_COUNT; sec++) {
        esp_err_t err = esp_partition_read(s_part,
                                           sec * STORAGE_SECTOR_SIZE,
                                           sec_buf,
                                           STORAGE_SECTOR_SIZE);
        if (err != ESP_OK) {
            free(sec_buf);
            vSemaphoreDelete(s_mutex);
            s_mutex = NULL;
            return err;
        }

        for (size_t j = 0; j < STORAGE_SLOTS_PER_SEC; j++) {
            const storage_slot_t *s = &sec_buf[j];
            if (!slot_is_intact(s)) {
                continue;  // 空白槽或断电残包，直接跳过
            }
            //全局第几行
            size_t idx = sec * STORAGE_SLOTS_PER_SEC + j;

            /* 找到数据，找全盘最大的 seq -> 确定下次写指针位置 */
            if (!has_any || s->seq > max_seq) {
                has_any  = true;
                max_seq  = s->seq;
                max_slot = idx;
            }

            /* 找待补发记录 (VALID) 中最小的 seq -> 确定下次最先补发哪一条 */
            if (s->state == STORAGE_STATE_VALID) {
                pending_cnt++;
                if (!has_valid || s->seq < min_valid_seq) {
                    has_valid      = true;
                    min_valid_seq  = s->seq;
                    min_valid_slot = idx;
                }
            }
        }
    }

    free(sec_buf);  // 扫完立刻还给堆区！

    /* 5. 根据扫描结果恢复 4 个运行指针 */
    if (!has_any) {
        s_write_slot  = 0;
        s_read_slot   = 0;
        s_next_seq    = 1;
        s_pending_cnt = 0;
    } else {
        s_next_seq    = max_seq + 1;
        s_write_slot  = (max_slot + 1) % STORAGE_TOTAL_SLOTS;
        s_pending_cnt = pending_cnt;
        s_read_slot   = has_valid ? min_valid_slot : s_write_slot;
    }

    s_inited = true;
    ESP_LOGI(TAG, "storage init ok: addr=0x%06lX, pending=%zu, write_slot=%zu, read_slot=%zu, next_seq=%lu",
             (unsigned long)s_part->address, s_pending_cnt, s_write_slot, s_read_slot,
             (unsigned long)s_next_seq);
    return ESP_OK;
}

/* 辅助 1：检查 32 字节槽是不是全 0xFF（避开上次写半截断电留下的脏槽） */
static bool slot_is_blank(const storage_slot_t *s)
{
    const uint8_t *p = (const uint8_t *)s;
    for (size_t i = 0; i < STORAGE_SLOT_SIZE; i++) {
        if (p[i] != 0xFF) {
            return false;
        }
    }
    return true;
}

/* 辅助 2：确保 s_read_slot 指向下一条合法的 VALID 待补发记录 */
static esp_err_t advance_read_slot_to_next_valid(void)
{
    if (s_pending_cnt == 0) {
        s_read_slot = s_write_slot;
        return ESP_OK;
    }

    storage_slot_t tmp;

    /*  使用临时游标，避免读取失败时破坏原来的读指针 */
    size_t idx = s_read_slot;

    /*  最多遍历整个环形存储区一次 */
    for (size_t step = 0; step < STORAGE_TOTAL_SLOTS; step++) {

        /* 读取当前槽 */
        esp_err_t err = esp_partition_read(
            s_part,
            idx * STORAGE_SLOT_SIZE,
            &tmp,
            sizeof(tmp)
        );

        /* Flash 读取失败，保留原来的读指针和积压数量 */
        if (err != ESP_OK) {
            ESP_LOGE(TAG, "Flash读取失败，slot=%zu", idx);
            return err;
        }

        /* 找到完整且尚未补发的记录 */
        if (slot_is_intact(&tmp) &&
            tmp.state == STORAGE_STATE_VALID) {

            s_read_slot = idx;
            return ESP_OK;
        }

        /* 移动临时游标，环形回绕 */
        idx = (idx + 1) % STORAGE_TOTAL_SLOTS;
    }

    /* 4. RAM显示存在积压，但遍历整个Flash都没有找到 */
    ESP_LOGE(TAG, "Flash记录与积压数量不一致，pending=%zu",
             s_pending_cnt);

    return ESP_ERR_INVALID_STATE;
}

/*辅助 3：跨进新扇区（sec扇区）第 0 槽前，先擦白该 4KB 扇区（若写满整圈则自动丢弃该扇区最老数据） */
static esp_err_t erase_sector_for_write(size_t sec)
{
    /* 读的数据在擦除页则触发清除保护 */
    if (s_pending_cnt > 0 && (s_read_slot / STORAGE_SLOTS_PER_SEC) == sec) {
        size_t sec_end = (sec + 1) * STORAGE_SLOTS_PER_SEC;                     //下一页开头第0行
        size_t dropped = 0;                                                     //统计该扇区里有多少条待补发记录要被丢弃
        storage_slot_t tmp;
        //验证待补发数据有效个数，记录删了多少个
        for (size_t i = s_read_slot; i < sec_end; i++) {
            if (esp_partition_read(s_part, i * STORAGE_SLOT_SIZE, &tmp, sizeof(tmp)) == ESP_OK
                && slot_is_intact(&tmp) && tmp.state == STORAGE_STATE_VALID) {
                dropped++;
            }
        }
        //更新删掉的待补发数据个数，更新下一条待读槽位置，确保下一条待补发数据有效
        s_pending_cnt = (s_pending_cnt > dropped) ? (s_pending_cnt - dropped) : 0;
        s_read_slot = sec_end % STORAGE_TOTAL_SLOTS;
        advance_read_slot_to_next_valid();
        ESP_LOGW(TAG, "更新擦除的页数 %zu (删除待补发个数： %zu)", sec, dropped);
    }

    /* 【IDF自带】整扇区（4096 字节）擦除成全 0xFF */
    return esp_partition_erase_range(s_part, sec * STORAGE_SECTOR_SIZE, STORAGE_SECTOR_SIZE);
}

/* -------------------------------------------------------------------------
 * 1. 断网落盘：追加写入 1 条待补发记录到 Flash
 * ------------------------------------------------------------------------- */
esp_err_t storage_buf_push(const storage_record_t *rec)
{
    if (!s_inited) {
        return ESP_ERR_INVALID_STATE;
    }
    if (rec == NULL) {
        return ESP_ERR_INVALID_ARG;
    }

    xSemaphoreTake(s_mutex, portMAX_DELAY);  // 【FreeRTOS自带】加锁

    esp_err_t err = ESP_OK;
    storage_slot_t tmp;

    /* 找到一个干净空白槽（到扇区第 0 槽就整页擦白；在扇区中间则确认全 0xFF，脏槽自动跳过） */
    for (size_t step = 0; step <= STORAGE_SLOTS_PER_SEC; step++) {
        if ((s_write_slot % STORAGE_SLOTS_PER_SEC) == 0) {
            err = erase_sector_for_write(s_write_slot / STORAGE_SLOTS_PER_SEC);
            if (err != ESP_OK) {
                goto unlock;
            }
            break;
        }
        //页中操作
        err = esp_partition_read(s_part, s_write_slot * STORAGE_SLOT_SIZE, &tmp, sizeof(tmp));
        if (err != ESP_OK) {
            goto unlock;
        }
        if (slot_is_blank(&tmp)) {
            break;  // 干净空槽，可以直接写！
        }
        /* 不是全 0xFF（上次写半截断电留下的残废槽），跳过一格 */
        s_write_slot = (s_write_slot + 1) % STORAGE_TOTAL_SLOTS;
    }

    /* 拼装 32 字节记录槽 */
    storage_slot_t slot;
    memset(&slot, 0xFF, sizeof(slot));   // reserved[8] 保持 0xFF
    slot.magic       = STORAGE_SLOT_MAGIC;
    slot.seq         = s_next_seq;
    slot.timestamp_s = rec->timestamp_s;
    slot.temperature = rec->temperature;
    slot.humidity    = rec->humidity;
    slot.speed       = rec->speed;
    slot.crc16       = calc_crc16((const uint8_t *)&slot, offsetof(storage_slot_t, crc16));
    slot.state       = STORAGE_STATE_VALID;

    size_t slot_offset = s_write_slot * STORAGE_SLOT_SIZE;      //行数换算成Flash内存偏移量（分区起始第几个字节）

    /* 两阶段写入（防写一半断电）：先写前 28 字节数据，再写最后 4 字节 state 盖章生效（只要盖章了，那前面的一定就写好了） */
    err = esp_partition_write(s_part, slot_offset, &slot, offsetof(storage_slot_t, state));
    if (err != ESP_OK) {
        goto unlock;
    }
    err = esp_partition_write(s_part,
                              slot_offset + offsetof(storage_slot_t, state),
                              &slot.state,
                              sizeof(slot.state));
    if (err != ESP_OK) {
        goto unlock;
    }

    /* 写入成功后更新内存游标 */
    if (s_pending_cnt == 0) {
        s_read_slot = s_write_slot;
    }
    s_pending_cnt++;
    s_next_seq++;
    s_write_slot = (s_write_slot + 1) % STORAGE_TOTAL_SLOTS;

unlock:
    xSemaphoreGive(s_mutex);  // 【FreeRTOS自带】还锁
    return err;
}

/* -------------------------------------------------------------------------
 * 2. 只读最早 1 条待补发记录（不改 Flash，收到 PUBACK 后再调 ack）
 * ------------------------------------------------------------------------- */
esp_err_t storage_buf_peek(storage_record_t *out_rec)
{
    if (!s_inited) {
        return ESP_ERR_INVALID_STATE;
    }
    if (out_rec == NULL) {
        return ESP_ERR_INVALID_ARG;
    }

    if (xSemaphoreTake(s_mutex, portMAX_DELAY) != pdTRUE) {
        return ESP_ERR_TIMEOUT;
    }

    if (s_pending_cnt == 0) {
        err = ESP_ERR_NOT_FOUND;
        goto unlock;
    }

    storage_slot_t slot;
    esp_err_t err = esp_partition_read(s_part, s_read_slot * STORAGE_SLOT_SIZE, &slot, sizeof(slot));
    if (err == ESP_OK) {
        if (!slot_is_intact(&slot) || slot.state != STORAGE_STATE_VALID) {
            err = ESP_ERR_INVALID_STATE;
        } else {
            out_rec->seq         = slot.seq;
            out_rec->timestamp_s = slot.timestamp_s;
            out_rec->temperature = slot.temperature;
            out_rec->humidity    = slot.humidity;
            out_rec->speed       = slot.speed;
        }
    } else {
        ESP_LOGE(TAG, "Flash读取失败，slot=%zu，err=%s",s_read_slot, esp_err_to_name(err));

        goto unlock;
    }

    unlock:
        xSemaphoreGive(s_mutex);
        return err;
}