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
| [`components/storage_buf/`](components/storage_buf/) | 管理 `storage` 分区，提供追加记录、读取最早记录、确认消费和启动恢复。 |
| [`components/ota_service/`](components/ota_service/) | 检查固件版本，通过 HTTPS 下载并写入备用应用分区，协调重启与启动后验证。 |

## 4. 采集与上报

### Modbus 采集

ESP32-S3 作为 Modbus RTU 主站，通过 RS‑485 读取从站的保持寄存器。首版只提供初始化和同步读取两个接口。主站在启动时初始化一次，采集任务按采样周期调用读取接口。**函数返回值表示读取状态，寄存器原始值写入调用方提供的 `out_regs` 数组。**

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
| `uint32_t timeout_ms` | `500` | 每次发送请求后等待完整应答的最长时间，单位为毫秒。 |

引脚按实际接线填写。主站与从站的波特率、数据位、校验位和停止位应一致。 [ESP32-S3 UART 与 RS‑485 方向控制](https://docs.espressif.com/projects/esp-idf/zh_CN/latest/esp32s3/api-reference/peripherals/uart.html)

**一次读取如何完成**

1. **检查参数。** `slave_id` 取 1～247，`start_addr` 为从 0 开始的协议地址，`count` 取 1～125。末地址 `start_addr + count - 1` 不得超过 `0xFFFF`。调用方须为 `out_regs` 准备至少 `count` 个 `uint16_t` 元素。 [Modbus 功能码 0x03](https://www.modbus.org/docs/Modbus_Application_Protocol_V1_1b3.pdf#page=15)
2. **发送请求。** 主站取得总线互斥锁，向指定从站发送 `0x03` 读请求，携带起始地址和寄存器数量。互斥锁覆盖整次请求和应答，同一时刻只处理一条请求。
3. **等待应答。** 主站核对站号、功能码、数据长度和 CRC16。超过 `timeout_ms` 返回 `ESP_ERR_TIMEOUT`，收到异常应答或校验失败时返回错误。
4. **写入数组。** 整帧校验通过后，主站将每两个数据字节按高字节在前的顺序合成一个 `uint16_t`。地址 `start_addr + i` 的值写入 `out_regs[i]`。读取结束时释放互斥锁，采集任务只在返回 `ESP_OK` 后使用数组中的数据。

例如，调用 `modbus_master_read_holding_regs(1, 0x0000, 2, regs)` 读取 1 号从站的两个连续寄存器。若应答的数据区为 `01 00 02 58`，则 `regs[0]` 对应地址 `0x0000`，值为 256，`regs[1]` 对应地址 `0x0001`，值为 600。采集任务再按点表换算成实际测量值。

**采集任务与点表**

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
2. 只有事件的 `msg_id` 与本次发布的消息 ID 匹配时，接口才返回 `ESP_OK`。网关任务随后释放内存中的直发记录，或推进 Flash 补传队列的消费位置，再发送下一条。
3. 发送失败、断线或等待超时时，网关把直发记录写入 Flash。若本次是补传，则保留原记录和消费位置。后续重试沿用原 `sample_id`，忽略已结束请求的迟到应答。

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

## 5. 断网缓存与补传

1. **启动恢复**。初始化 NVS、恢复 Flash 队列，再启动采集和网络服务。设备开机后未连上云端期间，采样记录进入 Flash。
2. **在线直发**。MQTT 已连接且 Flash 无积压时，从内存队列发布新采样。网关任务持有在途记录，直到收到匹配的发布确认。连接中断、发布失败或等待确认超时时，将仍待确认的记录持久化。
3. **离线追加**。Wi‑Fi 未就绪或 MQTT 会话未建立时，采样任务持续运行，网关任务顺序写入 `storage` 分区。Wi‑Fi 已连通但 Broker 不可用时走同一条路径。
4. **恢复补传**。MQTT 恢复连接后，从 Flash 按采集顺序发送。首版只保留一条在途遥测，每条收到确认后推进消费位置，再发送下一条。补传期间新采样追加到队尾。再次断线时，从最早未确认记录继续；每次重发沿用原 `sample_id`。
5. **容量与故障**。首版队列满时保留已缓存记录，对未能写入的新样本计数并报告存储状态。Flash 写入或读取失败时记录错误，并保留能确定完整的记录。若业务需要优先保留最新样本，可再调整溢出策略。

离线队列采用顺序追加、按扇区回收的持久化环形结构。记录包含格式版本、长度、校验和及提交标记。启动时恢复读写位置并识别写到一半的记录。消费位置完成持久化后，再回收对应的已消费扇区。应用任务统一协调记录去向，MQTT 回调只投递事件，Flash 读写由存储模块串行处理。

首版的掉电恢复范围是已经写入 Flash 并提交的记录。在线直发期间，设备若在收到确认或持久化之前突然掉电，内存中的在途样本可能丢失。若后续要求覆盖这一窗口，可改为采样后先持久化、收到确认后再消费，并重新估算 Flash 写入量。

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
| 2 | Modbus 点表与单传感器轮询 | 能读出已知寄存器值，解码结果与传感器显示一致，能观察到超时和异常。 |
| 3 | 验证 Wi‑Fi 接入，联调 MQTT 与订阅端 | 验证获取 IPv4、掉线清除状态和自动重连。订阅端收到真实采样，网关独立判断 MQTT 会话就绪并处理 Broker 确认。 |
| 4 | Flash 队列、掉电恢复与补传 | 验证 Wi‑Fi 断开、Broker 停止、离线重启、补传中再次断线、分区写满，恢复后能按序补传已提交记录。 |
| 5 | HTTPS OTA 与回滚 | 完成一次升级，验证下载中断和新固件自检失败的处理，并检查重启前后的 Flash 积压数据。 |

## 8. 待补充的联调参数

- **硬件**　ESP32-S3 模组型号、Flash 与 PSRAM 容量、RS‑485 收发器、串口与方向控制引脚。
- **传感器**　RTU 或 TCP、设备数量、地址和寄存器表、采样周期、超时与重试次数。
- **云端**　Broker 平台、证书与设备鉴权方式、主题规范、订阅端数据格式。
- **数据保留**　目标离线时长、分区占用上限、满载策略、补传速率与掉电保留范围。
- **OTA**　固件发布地址、版本规则、升级触发方式、自检项与发布流程。
