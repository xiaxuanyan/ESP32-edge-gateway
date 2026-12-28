# ESP32-S3 工业边缘网关设计

## 1. 项目目标

ESP32-S3 作为工业传感器与云端之间的网关。设备通过 Modbus 定时读取传感器寄存器，将读数转换为统一的遥测消息，再通过 Wi‑Fi 接入网络，使用运行在 TCP 上的 MQTT 把数据发布到云端 Broker。订阅端从 Broker 接收数据，用于展示、存储或告警。

当 Wi‑Fi 断开、Broker 不可用或 MQTT 发布未获确认时，网关继续采集，并把待发数据写入 Flash。MQTT 会话恢复后，网关优先补传积压数据。固件通过独立的 OTA 模块在线更新。

本文记录首版实现方案。传感器接口、寄存器表、采样周期、云端参数以及板卡 Flash 容量将在联调前确认。

## 2. 系统架构

```mermaid
flowchart LR
    sensor["工业传感器"] -->|Modbus| poll["Modbus 轮询与数据解码"]
    poll --> route["网关任务与遥测队列"]
    route -->|离线或发布失败| flash[("Flash 离线队列")]
    flash -->|MQTT 恢复后按序读取| route
    route --> mqtt["MQTT 发布"]
    mqtt -->|Wi-Fi 接入，MQTT over TCP / TLS| broker["云端 MQTT Broker"]
    broker -->|订阅主题| subscriber["上位机 / Web 服务 / 数据平台"]
    firmware["固件服务器"] -->|HTTPS| ota["网关 OTA 更新"]
```

首版按 **Modbus RTU / RS‑485** 规划传感器侧接入，实际接口按传感器规格确定。如果传感器使用 Modbus TCP，`modbus_master` 负责调整传输层，采样记录和云端消息格式继续复用。

## 3. 模块职责与代码落点

| 路径 | 职责 |
| --- | --- |
| [`main/`](main/) | `app_main()` 初始化基础服务和各组件，启动网关任务。 |
| [`app_Task/`](app_Task/) | 调度采集、发布与补传，维护在线状态，处理 MQTT 确认，决定何时写入 Flash。实现时作为 ESP-IDF 组件接入构建。 |
| [`components/config/`](components/config/) | 提供网关标识、传感器点表、采样周期、网络和云端配置。可变配置可经 NVS 持久化。 |
| [`components/modbus_master/`](components/modbus_master/) | 初始化 Modbus RTU 主站，发送读取请求，校验从站应答，将保持寄存器的原始值写入调用方数组。 |
| [`components/net_wifi/`](components/net_wifi/) | 启动 Wi‑Fi STA，处理断线重连，通过 FreeRTOS 事件组提供 IPv4 就绪状态。 |
| [`components/mqtt_service/`](components/mqtt_service/) | 管理 MQTT 会话，发布遥测和状态消息，将连接状态与发布确认交给网关任务。 |
| [`components/storage_buf/`](components/storage_buf/) | 管理 Flash 离线队列，负责启动恢复、追加采样、只读队首、标记已确认和查询积压条数。 |
| [`components/ota_service/`](components/ota_service/) | 检查固件版本，通过 HTTPS 下载并写入备用应用分区，协调重启与启动后验证。 |

## 4. 采集与上报

### Modbus 采集

ESP32-S3 作为 Modbus RTU 主站，通过 RS‑485 读取从站的保持寄存器。[公共头文件](components/modbus_master/modbus_master.h) 只暴露初始化和同步读取两个接口。调用方启动时初始化一次，随后按采样周期发起读取。**函数返回值表示读取状态，寄存器原始值写入调用方提供的 `out_regs` 数组。**

| 接口 | 用途 |
| --- | --- |
| `esp_err_t modbus_master_init(const modbus_master_config_t *cfg)` | 根据配置设置 UART 引脚、波特率和收发方向，安装串口驱动并创建总线互斥锁。初始化成功后返回 `ESP_OK`。 |
| `esp_err_t modbus_master_read_holding_regs(uint8_t slave_id, uint16_t start_addr, uint16_t count, uint16_t *out_regs)` | 发送功能码 `0x03` 的请求，同步等待并校验应答。成功时按地址递增顺序写入 `count` 个寄存器值，返回 `ESP_OK`。 |

**初始化配置 `modbus_master_config_t`**

| 字段 | 示例值 | 用途 |
| --- | --- | --- |
| `uart_port_t uart_num` | `UART_NUM_1` | 选择连接 RS‑485 收发器的串口。 |
| `int tx_pin` | `17` | UART 发送引脚。 |
| `int rx_pin` | `18` | UART 接收引脚。 |
| `int rts_pin` | `UART_PIN_NO_CHANGE` | 模块自动切换收发方向时填 `UART_PIN_NO_CHANGE`（`-1`）。由主站控制方向时填连接 DE/RE 的 GPIO。 |
| `int baud_rate` | `9600` | 串口波特率，单位为 bit/s。 |
| `uint32_t timeout_ms` | `500` | 填 `0` 时默认使用 500 ms。等待发送完成和接收整帧应答分别计时，等待总线锁另计。 |

引脚按实际接线填写。主站与从站的波特率、数据位、校验位和停止位应一致。 [ESP32-S3 UART 与 RS‑485 方向控制](https://docs.espressif.com/projects/esp-idf/zh_CN/latest/esp32s3/api-reference/peripherals/uart.html)

#### 读取流程与内部函数

[`modbus_master.c`](components/modbus_master/modbus_master.c) 将请求组帧、串口接收和应答解析拆开。公开读取接口负责检查参数、协调总线访问和返回结果，采集任务无需直接调用内部函数。

1. **检查参数。** `modbus_master_read_holding_regs()` 先检查初始化状态。站号取 1～247，寄存器数量取 1～125，末地址 `start_addr + count - 1` 不能超过 `0xFFFF`。调用方提供非空数组，至少容纳 `count` 个 `uint16_t` 元素。[Modbus 功能码 0x03](https://www.modbus.org/docs/Modbus_Application_Protocol_V1_1b3.pdf#page=15)
2. **组帧。** `mb_build_read_holding_req()` 写入站号和功能码 `0x03`，调用 `write_put16()` 按高字节在前写入起始地址和数量，再由 `write_crc16()` 调用 `crc16()` 计算校验值，按低字节在前追加 CRC，组成 8 字节请求帧。
3. **发送。** 读取接口取得互斥锁，清空 UART 残留输入，发送完整请求并等待发送完成。互斥锁覆盖发送、接收和解析，取得锁后无论成功或失败都会释放。
4. **接收。** `mb_receive_holding()` 逐字节读取，每次只等待整帧超时预算中剩余的时间。正常帧共 `5 + 2 × count` 字节，若第 3 字节声明的数据长度与请求不符，立即返回错误。遇到异常功能码 `0x83` 时只收满 5 字节就交给解析函数，避免继续等待正常帧的长度。
5. **校验并写入数组。** `mb_parse_read_holding_resp()` 检查最小帧长、CRC16、站号、功能码和数据长度。全部通过后，`read_put16()` 按高字节在前合成寄存器值，将地址 `start_addr + i` 的值写入 `out_regs[i]`。

**只有返回 `ESP_OK` 时，数组才包含本次读取的新数据。** 失败时数组保持原值。一次调用只发起一次请求，后续轮询由调用方调度。

| 返回值 | 典型原因 |
| --- | --- |
| `ESP_ERR_INVALID_STATE` / `ESP_ERR_INVALID_ARG` | 主站尚未初始化，或站号、寄存器范围、输出指针不合法。 |
| `ESP_ERR_TIMEOUT` | 等待互斥锁或发送完成超时，或在接收时限内未收齐应答。 |
| `ESP_ERR_INVALID_RESPONSE` | 收到错误站号、错误功能码、长度不符的应答或从站异常帧。 |
| `ESP_ERR_INVALID_CRC` | 收到的 CRC16 与本地计算结果不一致。 |
| `ESP_FAIL` | UART 读取失败或请求未完整写入。 |

以 `modbus_master_read_holding_regs(1, 0, 2, regs)` 为例，下表对应[电脑端模拟测试](tests/modbus_host/test_modbus.c)中的一组报文。

| 方向 | RTU 帧（十六进制） | 含义 |
| --- | --- | --- |
| 主站请求 | `01 03 00 00 00 02 C4 0B` | 从 1 号站的地址 0 开始读取两个保持寄存器。 |
| 从站应答 | `01 03 04 01 00 02 58 FB 55` | 数据区共 4 字节，`01 00` 解出 `regs[0] = 256`，`02 58` 解出 `regs[1] = 600`。 |

#### Modbus RTU 实测记录

**ESP32-S3 与 MThings 仿真从站的基本收发测试通过。** [构建配置](main/CMakeLists.txt) 默认使用 [`main.c`](main/main.c)。本次启用 `GATEWAY_MODBUS_TEST=ON`，由 [`modbus_test.c`](main/modbus_test.c) 独立轮询，不启动 Wi‑Fi 和 MQTT。

- **主站**使用 UART1，TX 接 GPIO17，RX 接 GPIO18，RS‑485 模块自动收发（RTS 为 `-1`）。通过 COM12 查看 `MB_TEST` 日志。
- **从站**由 MThings 通过 COM6 的 USB 转 RS‑485 适配器模拟。双方使用 9600 bit/s、8N1。主站每 2 秒向 1 号站发送一次 `0x03` 请求，读取地址 0 和 1，整帧接收超时为 500 ms。

| 测试项 | 操作与串口记录 | 结果 |
| --- | --- | --- |
| 初始化与连续读取 | UART1 初始化成功，`#1～#49` 每次读到 `[256, 600]`，累计失败 0 次。 | 通过 |
| 运行中更新寄存器 | 在 MThings 修改两个固定值，`#88～#106` 读到 `[1234, 5678]`，累计失败仍为 0。 | 通过 |
| 从站停用与恢复 | 停用 COM6 仿真通道，`#169～#181` 连续 13 次返回 `ESP_ERR_TIMEOUT`。重新启用后，`#182` 恢复读取 `[1234, 5678]`，主站未重启。 | 通过 |
| 站号不匹配与恢复 | 从站站号由 1 改为 2，主站仍请求 1 号站。`#210～#220` 连续超时 11 次，改回 1 后 `#221` 恢复读取。 | 通过 |
| 无符号 16 位边界值 | `#255～#257` 读到 `[0, 65535]`，交换两项后 `#259～#260` 读到 `[65535, 0]`，顺序和数值正确。 | 通过 |

`failures` 记录本次启动以来的累计失败次数，恢复通信后继续保留。截至 `#260`，24 次失败均来自上述两次人为中断（13 + 11）。站号不匹配时，1 号站没有应答，因此日志显示超时。收到其他站号的完整应答时，解析函数会返回 `ESP_ERR_INVALID_RESPONSE`。

**待验证**　预定的 10 分钟连续稳定性测试本轮未执行。真实传感器点表换算、Modbus 采集经 Wi‑Fi 和 MQTT 上报仍需联调。

#### 采集任务与点表（规划）

点表为每个测点定义从站地址、功能码、寄存器起始地址和数量、数据类型、字节序或字序、比例系数、单位和采样周期。

采集任务按点表轮询，记录超时、协议异常和解码错误。对失败的读数标记质量或发出状态事件，供订阅端区分正常采样与通信故障。采样记录带上网关 ID、测点标识、采样时间和稳定的 `sample_id`。系统时钟未同步时，时间字段可为空，并保留启动后的运行时长。

### Wi‑Fi 接入

Wi‑Fi 组件以 STA 模式连接接入点。初始化流程创建 FreeRTOS 事件组，初始化 `esp_netif` 和默认事件循环，创建 STA 网络接口并注册事件回调，然后配置并启动 Wi‑Fi。代码通过 `CONFIG_GATEWAY_WIFI_SSID` 和 `CONFIG_GATEWAY_WIFI_PASSWORD` 读取接入点配置。 [Wi‑Fi 实现](components/net_wifi/net_wifi.c)

[`net_wifi.h`](components/net_wifi/net_wifi.h) 声明了三个公开接口。

| 接口 | 用途 |
| --- | --- |
| `esp_err_t net_wifi_init_sta(void)` | 初始化并启动 Wi‑Fi STA，注册 Wi‑Fi 和 IP 事件回调。 |
| `bool net_wifi_wait_connected(uint32_t timeout_ms)` | 最多等待指定毫秒数，拿到 IPv4 后返回 `true`。等待超时或事件组尚未创建时返回 `false`。等待结束会保留连接标志。 |
| `bool net_wifi_is_connected(void)` | 立即查询当前 IPv4 就绪标志。事件组尚未创建时返回 `false`。 |

内部回调 `wifi_event_handler()` 处理 Wi‑Fi 和 IP 事件，并维护事件组的 `WIFI_CONNECTED_BIT`（`BIT0`）。

| 事件 | 回调行为 |
| --- | --- |
| `WIFI_EVENT_STA_START` | 调用 `esp_wifi_connect()`，开始连接接入点。 |
| `IP_EVENT_STA_GOT_IP` | 记录获取到的 IPv4 地址，置位 `WIFI_CONNECTED_BIT`，唤醒等待网络就绪的任务。 |
| `WIFI_EVENT_STA_DISCONNECTED` | 清除 `WIFI_CONNECTED_BIT`，记录断开原因并立即发起重连。 |

当前 `app_main()` 先调用 `nvs_flash_init()`，再调用 `net_wifi_init_sta()` 启动 Wi‑Fi STA，随后用 `net_wifi_wait_connected(10000)` 等待 IPv4，最长等待 10 秒。接入 MQTT 后，网关任务可以用 `net_wifi_is_connected()` 查询 Wi‑Fi 状态，MQTT 组件负责判断会话是否就绪。 [应用入口](main/main.c)

### MQTT 上报

Wi‑Fi 拿到 IPv4 后，网关调用 `mqtt_service_start()` 启动 MQTT 客户端，再用 `mqtt_service_wait_connected(timeout_ms)` 等待 Broker 建立会话。会话就绪后，网关任务逐条发布采样，每条都要等到 Broker 确认后再处理下一条。

[`mqtt_service.h`](components/mqtt_service/mqtt_service.h) 声明了四个公开接口，首版按下表约定实现。

| 接口 | 用途 |
| --- | --- |
| `esp_err_t mqtt_service_start(void)` | 创建 FreeRTOS 事件组，初始化 MQTT 客户端，注册事件回调并启动连接。返回 `ESP_OK` 表示客户端已启动。 |
| `bool mqtt_service_is_connected(void)` | 立即查询 MQTT 连接标志。客户端尚未启动或已断开时返回 `false`。 |
| `bool mqtt_service_wait_connected(uint32_t timeout_ms)` | 最多等待指定毫秒数。会话就绪时返回 `true` 并保留连接标志，超时或客户端尚未启动时返回 `false`。 |
| `esp_err_t mqtt_service_publish_sync(const char *topic, const char *payload, uint32_t timeout_ms)` | 以 QoS 1 向 `topic` 发布 `payload`，等待本条消息的确认。收到匹配的确认后返回 `ESP_OK`，等待超时返回 `ESP_ERR_TIMEOUT`，发送失败或断线时返回错误。 |

MQTT 事件回调负责更新连接状态、通知等待中的任务。网关任务负责根据发布结果处理采样。 [ESP-MQTT 事件说明](https://docs.espressif.com/projects/esp-mqtt/en/latest/esp32/)

| 事件 | 回调行为 |
| --- | --- |
| `MQTT_EVENT_CONNECTED` | 置位 `MQTT_CONNECTED_BIT`，唤醒等待会话就绪的任务。 |
| `MQTT_EVENT_DISCONNECTED` | 清除 `MQTT_CONNECTED_BIT`，通知正在等待发布确认的任务连接已断开。 |
| `MQTT_EVENT_PUBLISHED` | 收到 Broker 的发布确认，将事件中的 `msg_id` 交给等待发布结果的任务。 |
| `MQTT_EVENT_ERROR` | 记录错误类型和原因，供连接或发布失败时排查。 |

**收到发布应答后如何处理采样**

1. 网关任务调用 `mqtt_service_publish_sync()`。组件记录 `esp_mqtt_client_publish()` 返回的消息 ID，等待这条消息的 QoS 1 应答（`PUBACK`）。
2. 只有事件的 `msg_id` 与本次发布的消息 ID 匹配时，接口才返回 `ESP_OK`。直发成功后释放内存中的记录。补传成功后由网关任务调用 `storage_buf_ack()`，确认写入 Flash 后再处理下一条。
3. 发送失败、断线或等待超时时，网关调用 `storage_buf_push()` 保存未获确认的直发记录。若本次是补传，则保留原记录，不重复入队，也不调用 `storage_buf_ack()`。

**上报主题与消息格式**

首版主题建议使用 `gateways/{gateway_id}/telemetry` 上报采样，使用 `gateways/{gateway_id}/status` 上报连接状态、固件版本和队列积压等信息。遥测采用 **QoS 1**、`retain=false`。部署时使用 MQTT over TLS、验证 Broker 证书，并为设备分配单独的凭证和主题权限。

以下是单条遥测示例，点位名称和数据格式后续可按云端接口调整。

```json
{
  "schema_version": 1,
  "gateway_id": "gw-001",
  "sample_id": "4bd2a733-2653-494c-a586-e8d347a667bc",
  "slave_id": 1,
  "point_id": "temperature",
  "timestamp": "2026-01-01T00:00:00Z",
  "uptime_ms": 120000,
  "value": 23.6,
  "unit": "°C",
  "quality": "ok"
}
```

QoS 1 允许重复投递，订阅端按 `gateway_id` 和 `sample_id` 去重。`PUBACK` 表示 Broker 已确认收到消息。若后续要求订阅端实际入库后才清除设备缓存，需要增加应用层回执。

## 5. Flash 离线缓存与补传

本节按 [`storage_buf.h`](components/storage_buf/storage_buf.h) 定义首版接口及预期行为，Flash 读写和掉电恢复尚待实现与验证。网关任务决定何时保存、发布和确认，`storage_buf` 负责管理 [`partitions.csv`](partitions.csv) 中的 4 MiB `storage` 分区。

### 业务记录 `storage_record_t`

一次采样的温度、湿度和转速合并为一条记录，按条写入、补传和确认。

| 字段 | 类型 | 来源与含义 |
| --- | --- | --- |
| `seq` | `uint32_t` | `storage_buf_push()` 在保存时分配递增序号。调用方无需填写，可在补传时通过 `peek` 读出。 |
| `timestamp_s` | `uint32_t` | 采集任务填写采样时距本次开机的秒数。重启后重新计时，不能直接当作 UTC 时间。 |
| `temperature` | `uint16_t` | 本次采样的温度值。 |
| `humidity` | `uint16_t` | 本次采样的湿度值。 |
| `speed` | `uint16_t` | 本次采样的转速值。 |

三个测量值的单位和缩放系数由传感器点表约定。Flash 内部的确认标志 `state` 由存储模块维护，不属于公开的 `storage_record_t`。

### 五个公开接口

| 接口 | 用途与返回值 |
| --- | --- |
| `esp_err_t storage_buf_init(void)` | 开机时定位 `storage` 分区，扫描有效记录，恢复读写位置和待补发条数。初始化成功后再访问队列。 |
| `esp_err_t storage_buf_push(const storage_record_t *rec)` | 向队尾追加一条采样，内部处理跨扇区写入和擦除。返回 `ESP_OK` 后，调用方才可释放待保存的记录。 |
| `esp_err_t storage_buf_peek(storage_record_t *out_rec)` | 将最早一条待补发记录复制到 `out_rec`，保留队首和积压条数。队列为空时返回 `ESP_ERR_NOT_FOUND`。 |
| `esp_err_t storage_buf_ack(void)` | 将刚刚读出的队首记录的 `state` 写为 `0x00000000`。写入成功后推进队首，待补发条数减一。 |
| `size_t storage_buf_pending_count(void)` | 返回当前仍待补发的记录条数，用于决定是否补传和上报积压情况。查询本身不改变队列。 |

### 采样写入与 MQTT 补传

1. **决定采样去向。** MQTT 已连接且积压为零时，网关直接发布新采样。Wi‑Fi 断开、Broker 不可用、直发未获确认或已有积压时，调用 `storage_buf_push()` 将新采样追加到队尾。
2. **读取队首。** MQTT 恢复后，网关调用 `storage_buf_peek()`。返回 `ESP_ERR_NOT_FOUND` 表示补传结束。其他读取错误需要记录并暂停补传，避免使用无效数据。
3. **等待发布确认。** 网关将读出的记录编码后交给 `mqtt_service_publish_sync()`，以 QoS 1 发布。超时、断线或发送失败时，下一轮从同一条记录重试。
4. **持久化确认。** 只有收到匹配的 `PUBACK`，且发布接口返回 `ESP_OK` 后，网关才调用 `storage_buf_ack()`。确认写入成功后再读取下一条。若写入失败，暂停补传并核对队首状态。

例如，Flash 中依次积压了序号 41 和 42 两条记录。读取 41 后，即使发布超时，积压仍为 2 条。重试收到 `PUBACK` 并成功执行 `ack` 后，积压才降为 1 条，下次 `peek` 读到 42。

### 满载与掉电恢复

- **按扇区覆盖。** 分区写满后，擦除最旧扇区以保存新采样。该扇区中尚未确认的记录会一起丢失，积压条数应扣除被覆盖的待补发记录。一次擦除可能影响多条记录。
- **保护正在补传的队首。** `storage_buf_ack()` 不接收序号。网关任务一次只补传一条，等待应答期间应避免新写入覆盖该条记录，否则迟到的确认可能误标下一条记录。
- **重启恢复。** 启动扫描时跳过已确认和未写完整的记录，从最早仍有效的待补发记录继续。尚未写入 Flash 的内存采样可能因掉电丢失。若在收到 `PUBACK` 后、写入确认标志前掉电，重启后可能重复发送。
- **区分标识。** `seq` 标识离线记录，MQTT 的 `msg_id` 用于匹配本次发布应答。第 4 节规划的云端去重字段 `sample_id` 尚未包含在当前结构体中，联调时需明确如何在直发和补传之间保持一致。

可缓存时长按 `队列可用字节数 ÷（每秒产生的记录数 × 每条记录的平均占用字节数）` 估算。每条记录占用需要计入记录头、校验和及对齐开销，补传速率需要高于同期新数据的产生速率，积压才会逐步清空。

## 6. Flash 分区与 OTA

当前 [`partitions.csv`](partitions.csv) 定义了 NVS、OTA 状态、PHY 初始化区、两个各 3 MiB 的 OTA 应用槽和 4 MiB 的 `storage` 分区。这张表需要约 10.1 MiB 的 Flash 地址空间。启用前先确认板上的实际 Flash 容量，并在 `sdkconfig.defaults` 中选择 `esp32s3` 和自定义分区表。若实物 Flash 小于所需空间，先按固件体积和缓存时长调整分区。

OTA 由单独任务执行，首版流程如下。

1. 收到升级请求后，检查目标芯片、固件版本和镜像大小。
2. 通过 HTTPS 下载镜像，验证服务器证书和固件完整性，把镜像写到非运行的 OTA 槽。传输或校验失败时保持当前启动槽，并记录失败原因。
3. 镜像验证通过后，先提交待发送记录和队列状态，再切换启动分区并重启。
4. 启用 OTA 回滚。新固件启动后检查配置读取、离线队列恢复和主要任务启动，检查通过后标记镜像有效。自检以设备本地能力为主，避免将现场临时断网判断为固件损坏。 [ESP-IDF OTA 与回滚](https://docs.espressif.com/projects/esp-idf/en/stable/esp32s3/api-reference/system/ota.html)

固件槽与离线数据分区分开。升级联调需验证新版可以读取已缓存记录，回滚后也可以继续处理升级前的数据。

## 7. 实现顺序与验收

| 阶段 | 实现内容 | 验收 |
| --- | --- | --- |
| 1 | ESP32-S3 目标、分区配置、`app_main()` 与组件构建 | 工程可编译，设备启动后能读取基础配置和识别 `storage` 分区。 |
| 2 | Modbus 点表与单传感器轮询 | [仿真从站基本收发测试](#modbus-rtu-实测记录)已通过。待接入真实传感器，核对点表换算结果与传感器读数，并补做持续运行测试。 |
| 3 | 验证 Wi‑Fi 接入，联调 MQTT 与订阅端 | 验证获取 IPv4、掉线清除状态和自动重连。订阅端收到真实采样，网关独立判断 MQTT 会话就绪并处理 Broker 确认。 |
| 4 | Flash 队列、掉电恢复与补传 | 验证断网入队、重复读取不减计数、收到匹配的 `PUBACK` 后确认并减一、掉电重启恢复，以及写满时按最旧扇区覆盖。 |
| 5 | HTTPS OTA 与回滚 | 完成一次升级，验证下载中断和新固件自检失败的处理，并检查重启前后的 Flash 积压数据。 |

## 8. 待补充的联调参数

- **硬件**　ESP32-S3 模组型号、Flash 与 PSRAM 容量、RS‑485 收发器、串口与方向控制引脚。
- **传感器**　RTU 或 TCP、设备数量、地址和寄存器表、采样周期、超时与重试次数。
- **云端**　Broker 平台、证书与设备鉴权方式、主题规范、订阅端数据格式。
- **数据保留**　目标离线时长、每扇区可容纳的记录数、补传速率与掉电保留范围。
- **OTA**　固件发布地址、版本规则、升级触发方式、自检项与发布流程。
