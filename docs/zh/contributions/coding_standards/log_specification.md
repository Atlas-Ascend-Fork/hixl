# HIXL日志规范

> **适用场景**：本规范适用于HIXL仓运行时代码输出的日志、错误上报与运行事件日志，包括 `HIXL_LOG*`、`HIXL_EVENT`、`HIXL_CHK_*`、`LLM_*`、`ADXL_*` 等统一日志宏以及Python日志接口。新增或修改代码涉及日志时，开发与代码检视必须遵守本规范并逐条扫描；Markdown文档写作规范见[文档规范](docs_specification.md)。

## 规范列表

| 规范编号 | 规范名称 | 类别 | 严重级别 | 检查方式 |
|---------|---------|------|---------|---------|
| 1.1 | 日志统一使用英文 | 可读性 | 严重 | 自动+AI |
| 1.2 | 拼写与语法正确 | 可读性 | 一般 | AI |
| 1.3 | 禁止未知或自创缩写 | 可读性 | 一般 | AI |
| 1.4 | 禁止魔鬼数字 | 可读性 | 一般 | AI |
| 1.5 | 度量信息标明单位 | 可读性 | 严重 | AI |
| 1.6 | 单条日志不超过1024字节且不得换行 | 可读性 | 一般 | AI |
| 1.7 | 格式化占位符与参数一致 | 可读性/安全 | 严重 | 自动+AI |
| 2.1 | 日志级别与场景匹配 | 可定位性 | 严重 | AI |
| 2.2 | INFO日志不得包含跨级别错误词 | 可定位性 | 严重 | AI |
| 2.3 | 非业务错误不得滥用ERROR | 可定位性 | 致命 | AI |
| 2.4 | DEBUG/INFO日志具备定位价值 | 有效性 | 提示 | AI |
| 2.5 | 使用统一日志接口与宏 | 有效性 | 一般 | AI |
| 3.1 | 异常路径必须有日志 | 可定位性 | 严重 | AI |
| 3.2 | 失败日志包含错误描述与关键信息 | 可定位性 | 严重 | AI |
| 3.3 | 外部接口或系统调用失败记录API、返回码与关键参数 | 可定位性 | 严重 | AI |
| 3.4 | 越限错误给出当前值与合法范围 | 可定位性 | 严重 | AI |
| 3.5 | 配置错误给出错误项、值与期望值 | 可定位性 | 严重 | AI |
| 3.6 | 参数比较日志包含完整比较参数 | 可定位性 | 严重 | AI |
| 3.7 | 文件类错误输出文件名或路径 | 可定位性 | 严重 | AI |
| 4.1 | 禁止明文记录敏感信息 | 安全合规 | 致命 | AI |
| 4.2 | 禁止记录个人信息 | 安全合规 | 致命 | AI |
| 5.1 | 循环体内不得打印高频日志 | 有效性 | 严重 | AI |
| 5.2 | 重试循环不得重复打印底层错误 | 有效性 | 严重 | AI |
| 5.3 | 性能敏感数据面不得记录运行日志 | 有效性 | 严重 | AI |
| 5.4 | 生产或默认路径不得持续输出DEBUG | 有效性 | 一般 | AI |
| 6.1 | 外部参数校验与非本组件接口失败必须使用HIXL CHECK宏 | 可定位性/安全 | 严重 | AI |
| 6.2 | CHECK宏必须提供非空且可定位的错误描述 | 可定位性 | 严重 | AI |

**严重级别**：

- **致命**：安全合规红线，或会直接误导排障并导致严重事故。
- **严重**：会误导读日志、使日志无法检索或定位，或对性能产生明显影响。
- **一般**：日志可读但不规范，影响可维护性。
- **提示**：可读性或维护性改进建议。

代码检视严重性映射：致命 → Critical，严重 → High，一般 → Medium，提示 → Low。

**检查方式**：

- **自动**：`scripts/check_log_spec.py` 可自动判定。
- **自动+AI**：脚本覆盖其中一部分，其余需人工或AI结合上下文逐条扫描。
- **AI**：需结合上下文由人工或AI逐条判断。

## 1. 日志文案与格式规范

### 1.1 日志统一使用英文

- 日志文案必须使用英文，不得出现中文、中文标点、全角字符，不得使用拼音替代英文。
- 专业术语与通用缩写保留标准英文写法（如 `HCCS`、`RDMA`、`ACK`、`timeout`、`socket`）。
- 仅检查实际输出的日志文案；代码注释、文档、标识符及宏定义本身不适用。

**错误示例**：

```cpp
HIXL_LOGE(PARAM_INVALID, "参数非法，port=%u", port);
```

**正确示例**：

```cpp
HIXL_LOGE(PARAM_INVALID, "Invalid listen_port:%u, expected range [%u, %u]", port, kMinPort, kMaxPort);
```

### 1.2 拼写与语法正确

- 日志文案不得有英文单词拼写错误、语法错误，表达应完整、准确、无歧义。
- 日志中引用的真实函数名、方法名、宏名、类型名、协议字段等代码标识符，按源码拼写保留，不按自然语言词典纠错。
- 仅报告确凿的拼写或语法错误，不报告同义词替换、措辞风格或不地道表达。

**错误示例**：

```cpp
HIXL_LOGE(FAILED, "scale shape is not support");
```

**正确示例**：

```cpp
HIXL_LOGE(FAILED, "scale shape is not supported");
```

### 1.3 禁止未知或自创缩写

- 日志中仅使用通用的、行业可查的英文缩写；不得使用公司、部门、项目或内部代号类缩写。
- 算子名、算法名、张量维度、通信协议等有明确含义的缩写可正常使用。

**错误示例**：

```cpp
HIXL_LOGI("send to hccp acc ok");
```

**正确示例**：

```cpp
HIXL_LOGI("[HixlClient] use roce_config.retry_cnt=%u", retry_cnt_);
```

### 1.4 禁止魔鬼数字

- 日志中写死的状态码、枚举值、类型值等，若不查表无法理解其含义，应输出可读字符串或附加含义说明。
- 返回码变量、状态变量、阈值、尺寸、批次、通道数、对齐位、端口及计数等不视为魔鬼数字。

**错误示例**：

```cpp
HIXL_LOGI("route state:%d", static_cast<int32_t>(route.state));
```

**正确示例**：

```cpp
HIXL_LOGI("route state:%s", RouteStateToString(route.state));
```

### 1.5 度量信息标明单位

- 耗时、内存大小、带宽、频率等可能造成量级误解的度量值必须标明单位，且单位与实际值含义一致。
- 计数、下标、维度、层数、端口、表头等无单位语义的值不强制带单位。

**错误示例**：

```cpp
HIXL_LOGI("Disconnect timeout:%d", timeout_in_millis);
HIXL_LOGI("Transfer size:%zu", size);
```

**正确示例**：

```cpp
HIXL_LOGI("Disconnect timeout:%d ms", timeout_in_millis);
HIXL_LOGI("Transfer size:%zu bytes", size);
```

### 1.6 单条日志不超过1024字节且不得换行

- 单条日志按UTF-8编码计算不得超过1024字节，日志文案中不得包含 `\n`、`\r` 等换行符。
- 超长内容（如命令输出、批量配置、路由列表）应先聚合、摘要或截断后再输出；截断预算应包含前缀与后缀，并记录 `omitted` 数量或原始长度。
- 仅当源码可确定静态文案超长或显式写入换行时报告；动态长度不可确定的场景由开发按预算自行保证。

**错误示例**：

```cpp
HIXL_LOGI("cmd output:\n%s", full_output.c_str());
```

**正确示例**：

```cpp
HIXL_LOGI("[DefaultUrmaAdminExec] output length: %zu bytes", output.size());
```

批量内容可参考 `RouteGroup::DumpAll` 的做法：按1024字节预算拼接摘要，预留截断后缀，超长时记录 `omitted` 数量并以 `...` 结尾。

### 1.7 格式化占位符与参数一致

- 格式化占位符的数量、顺序和类型必须与实参一致；`*` 宽度或精度会消耗一个参数，`%%` 不消耗参数。
- 多行调用、字符串拼接、嵌套宏必须读取完整调用后整体解析，禁止仅凭grep单行定性；包装宏最终格式无法确认时不报告。
- 参数的指针有效性、类型对照表等安全细节以 [cpp-secure.md](cpp-secure.md) 第11章为准，本规范不重复维护。
- `*_NOLOG` 宏不得传入多余日志参数。

**错误示例**：

```cpp
HIXL_LOGI("local_engine:%s, remote_engine:%s, timeout:%d ms", local_engine.c_str(), remote_engine.c_str());
```

**正确示例**：

```cpp
HIXL_LOGI("local_engine:%s, remote_engine:%s, timeout:%d ms", local_engine.c_str(), remote_engine.c_str(),
          timeout_in_millis);
```

## 2. 日志级别与价值规范

### 2.1 日志级别与场景匹配

- **ERROR**：流程中止、接口或任务失败、资源创建失败、不变量破坏；至少说明失败对象与动作，并按3.2～3.5的适用要求补充错误描述、关键上下文、返回码/错误码、范围或期望值。
- **WARNING**：不影响最终结果但需要关注，如降级、重试前告警、清理失败、幂等跳过、配置回退、非致命系统调用失败后继续执行。
- **INFO / EVENT**：关键正常流程、配置生效、状态迁移、初始化完成、选路决策等运行事件；不得用于数据面或高频循环。
- **DEBUG**：仅用于问题定位细节，如重试原因、内部状态、详细参数；不得承载关键业务信息。
- 无法从源码确认日志场景时不报告，不强制改变原文措辞。

**错误示例**：

```cpp
HIXL_LOGI("Init engine failed, return");
return FAILED;
```

**正确示例**：

```cpp
HIXL_LOGE(FAILED, "Failed to initialize engine, ret:%u", ret);
```

上下文可继续运行时使用WARNING：

```cpp
HIXL_LOGW("[HixlServer] Call ctx_.SetCurrentContext() failed, ret:%u, msg type:%d", static_cast<uint32_t>(ctx_status),
          static_cast<int32_t>(msg->msg_type));
```

### 2.2 INFO日志不得包含跨级别错误词

- 最终展开级别为INFO的日志，其文案中不得出现 `error`、`fail`、`failure`、`warning`、`warn`、`debug`、`fatal` 等跨级别错误词。
- WARNING日志描述 `failed`、DEBUG日志描述 `exception` 属正常语义；`not found`、`unable to`、`cannot`、`not get` 等普通否定不算跨级别词。
- `error_code`、`errno`、`retry` 等字段名或动作词不得按子串误判；级别按宏完整展开后的最终级别判断。

**错误示例**：

```cpp
HIXL_LOGI("connect failed, ret:%d", ret);
```

**正确示例**：

```cpp
HIXL_LOGI("Start parsing options, total options count: %zu", options.size());
```

### 2.3 非业务错误不得滥用ERROR

- 不影响业务流程、被上层忽略或可继续运行的内部错误，不得使用ERROR，最多使用WARNING。
- `HIXL_LOGE` 没有级别门控，任何调用都会直接输出日志，滥用ERROR会污染根因定位。
- 仅在源码上下文能确认错误不影响业务流程、可恢复或被忽略时报告；无法确认业务影响时不报告。导致接口返回失败的ERROR属正确用法。

**错误示例**：

```cpp
HIXL_LOGE(FAILED, "Free device memory failed, dev_id:%u", dev_id);
```

**正确示例**：

```cpp
HIXL_LOGW("[HixlServer] Call ctx_.SetCurrentContext() failed, ret:%u, msg type:%d", static_cast<uint32_t>(ctx_status),
          static_cast<int32_t>(msg->msg_type));
```

幂等跳过等非错误早退可使用：

```cpp
HIXL_CHK_BOOL_RET_SPECIAL_STATUS(engine_->IsInitialized(), SUCCESS, "Already initialized");
```

### 2.4 DEBUG/INFO日志具备定位价值

- DEBUG/INFO日志应包含状态变化、对象、关键参数、结果或定位线索，禁止无上下文的固定文案。
- 不因句子短、风格普通或缺少主语而报告；短句但包含对象或参数时仍具备定位价值。

**错误示例**：

```cpp
HIXL_LOGI("enter");
HIXL_LOGI("done");
```

**正确示例**：

```cpp
HIXL_LOGD("Socket read completed, size:%zu bytes, fd:%d", len, fd);
```

### 2.5 使用统一日志接口与宏

- 业务日志必须使用 `HIXL_LOG*`、`HIXL_EVENT`、`HIXL_CHK_*` 等HIXL统一日志宏，或 `LLM_*`、`ADXL_*` 对应封装；Python运行时日志使用组件统一日志接口。
- 禁止在业务调用点使用 `printf`、`fprintf`、`std::cout`、`std::cerr`、Python `print`、`console.log` 承担运行时日志、状态或调试输出；禁止直调 `HIXL_RECORD`、`acllogRecord`、`DlogRecord`。
- 日志宏定义及包装实现、单元测试诊断输出、公共CLI或管道协议输出不适用；示例、脚本中非运行时日志按提示级别处理。
- 已命中1.1或1.2等更具体问题时，不再叠加报告本规则。

**错误示例**：

```cpp
printf("[Hixl] init failed\n");
```

**正确示例**：

```cpp
HIXL_LOGI("[HixlClient] use HCCL_RDMA_RETRY_CNT=%u", retry_cnt_);
```

## 3. 错误定位信息规范

### 3.1 异常路径必须有日志

- 错误返回、异常抛出、失败状态设置、资源清理失败等异常路径必须输出可定位日志，禁止静默返回或吞错。
- 正常早返回、可选分支、测试断言不适用。
- `ADXL_CHK_STATUS_RET` 对 `RESOURCE_EXHAUSTED` 经 `NeedErrorLog` 抑制日志属于设计例外。
- 通过会输出ERROR日志的CHECK宏（`HIXL_CHK_STATUS_RET`、`HIXL_CHK_STATUS`、`HIXL_CHK_BOOL_RET_STATUS`、`HIXL_CHK_ACL_RET`、`HIXL_CHK_ACL`、`HIXL_CHK_HCCL_RET`、`HIXL_CHK_HCCL`、`HIXL_CHECK_NOTNULL`）返回的路径视为已覆盖；`HIXL_CHK_BOOL_RET_SPECIAL_STATUS`、`HIXL_CHK_BOOL_RET_WARN_STATUS`、`LLM_*_NOLOG`、`ADXL_*` 的屏蔽路径及 `PRODUCT_SIDE_DEVICE` 下错误上报为空的路径仍需人工确认异常日志。

**错误示例**：

```cpp
llm::IpInfo llm_ip_info;
auto ret = llm::LLMUtils::IpToInt(ip_info.ip.GetString(), llm_ip_info.ip);
if (ret != SUCCESS) {
  return ret;
}
```

**正确示例**：

```cpp
llm::IpInfo llm_ip_info;
auto ret = llm::LLMUtils::IpToInt(ip_info.ip.GetString(), llm_ip_info.ip);
if (ret != SUCCESS) {
  HIXL_LOGE(ret, "Failed to convert ip:%s to an integer", ip_info.ip.GetString());
  return ret;
}
```

### 3.2 失败日志包含错误描述与关键信息

- 失败日志必须说明失败对象、执行动作以及具体原因或关键上下文，禁止只写 `failed`、`error occurred`、`exception` 等泛化词。
- ERROR日志应包含失败对象、关键输入、返回值或错误码及原因（按3.3～3.5的适用项补充）；同一调用链已输出完整定位信息且可关联时可不重复。
- 一般操作、系统或资源失败说明对象或动作即可，不强制补全当前值、期望值和错误码；越限或配置错误按3.4、3.5补充，外部接口失败按3.3补充。

**错误示例**：

```cpp
HIXL_CHK_STATUS_RET(GetHccnOutput(...), "Getting hccn output failed.");
```

**正确示例**：

```cpp
HIXL_CHK_STATUS_RET(GetHccnOutput(...), "Failed to get hccn_tool output, phy_device_id:%u, query:%s", phy_device_id,
                    query);
```

### 3.3 外部接口或系统调用失败记录API、返回码与关键参数

- 非本组件接口调用失败时，必须记录外部API名称、返回码或 `errno`/`strerror`、关键入参。
- 外部接口包括但不限于 `HCCL`、`ACL`、`DSMI`、`DCMI`、`HCOMM`、`securec`、JSON库、动态库加载以及 `socket`、`poll`、`read`、`write`、`open` 等系统调用。
- 已有专用CHECK宏的接口优先使用宏（宏会注入API名并上报错误），再在文案中补充关键参数；同一调用链已输出完整API、返回码和参数时不重复报告。

**错误示例**：

```cpp
HIXL_LOGE(FAILED, "Failed to set device.");
```

**正确示例**：

```cpp
HIXL_LOGE(FAILED, "Call api:aclrtSetDevice failed, ret:%d, device_id:%d", ret, device_id);
```

使用 `HIXL_CHK_ACL_RET`、`HIXL_CHK_HCCL_RET` 等宏时，宏已注入 `Call acl api:...` 或 `Call hccl api:...`，补充关键参数即可：

```cpp
HIXL_CHK_ACL_RET(aclrtSetDevice(device_id), "device_id:%d", device_id);
```

### 3.4 越限错误给出当前值与合法范围

- 日志明确表达越界、超限、范围非法或约束不满足时，必须同时输出当前值与合法范围或约束条件。
- 占位符或变量名不算实际值；无法确认具体范围时可给出约束表达式。
- 仅当日志语义明确为越限或范围非法时检查，一般失败不强制补充范围。

**错误示例**：

```cpp
HIXL_CHK_BOOL_RET_STATUS(phy_device_id >= 0, PARAM_INVALID, "Invalid phy_device_id:%d", phy_device_id);
```

**正确示例**：

```cpp
HIXL_CHK_BOOL_RET_STATUS(phy_device_id >= 0, PARAM_INVALID, "Invalid phy_device_id:%d, expected phy_device_id >= 0",
                         phy_device_id);
HIXL_CHK_BOOL_RET_STATUS(port >= kMinPort && port <= kMaxPort, PARAM_INVALID,
                         "Invalid listen_port:%u, valid range is [%u, %u]", port, kMinPort, kMaxPort);
```

### 3.5 配置错误给出错误项、值与期望值

- 配置项非法时，日志必须给出错误配置项或值，以及期望值或合法范围。
- 普通配置加载失败不强制补充无关信息；涉及敏感配置项时输出脱敏值，禁止输出密钥明文。

**错误示例**：

```cpp
HIXL_LOGE(PARAM_INVALID, "Invalid config");
```

**正确示例**：

```cpp
HIXL_LOGE(PARAM_INVALID, "Invalid config key:%s, value:%d, expected value in [%d, %d]", key, value, kMinValue,
          kMaxValue);
```

敏感配置项须按4.1输出脱敏值，不得示例为明文。

### 3.6 参数比较日志包含完整比较参数

- 日志记录参数比较结果时，应包含实际参与比较且对定位有意义的当前值、期望值或关键参数。
- 不要求打印与比较无关的局部变量。

**错误示例**：

```cpp
HIXL_LOGE(FAILED, "version mismatch");
```

**正确示例**：

```cpp
HIXL_LOGE(FAILED, "Version mismatch, local:%s, remote:%s, expected:%s", local_version.c_str(), remote_version.c_str(),
          expected_version.c_str());
```

### 3.7 文件类错误输出文件名或路径

- 文件、目录、配置或模型操作失败时，日志必须输出文件名或路径，且能从源码确认路径或文件名进入日志。
- 仅在文件类操作场景适用；输出路径过长时按1.6截断或使用摘要，但应保留可定位信息。

**错误示例**：

```cpp
HIXL_LOGE(FAILED, "Failed to open config");
```

**正确示例**：

```cpp
HIXL_CHK_BOOL_RET_STATUS(fd >= 0, PARAM_INVALID,
                         "Call api:open failed, path:%s, flags:%d, ret:%d, errno:%d, error:%s", resolved_path,
                         kOpenFlags, fd, errno, strerror(errno));
```

## 4. 安全合规规范

### 4.1 禁止明文记录敏感信息

- 密码、密钥、token、私钥/PEM、凭据、证书等敏感信息的真实值不得以明文输出。
- 仅当日志实际打印真实敏感值时才报告；日志中仅出现 `password`、`token`、`key`、`secret` 等单词但未输出真实值时不报告；源码硬编码敏感信息按 [cpp-secure.md](cpp-secure.md) 12.1报告。
- 敏感配置应输出脱敏值，如 `<redacted>`、长度或指纹；源码硬编码敏感信息另见 [cpp-secure.md](cpp-secure.md) 12.1。
- 检视意见和报告中的敏感证据必须使用 `[REDACTED]` 替换，任何输出不得包含原始敏感值。

**错误示例**：

```cpp
// 错误：value 可能含 tls_config.key_pem 明文
for (const auto &pair : options) {
  HIXL_LOGD("  option key: \"%s\", value: \"%s\"", pair.first.GetString(), pair.second.GetString());
}
```

**正确示例**：

```cpp
// 示意：位于 HixlOptions::Parse，RedactOptionValue 为 hixl_options.cc 内部辅助函数
HIXL_LOGI("Start parsing options, total options count: %zu", options.size());
for (const auto &pair : options) {
  const std::string redacted = RedactOptionValue(pair.first.GetString(), pair.second.GetString());
  HIXL_LOGI("  option key: \"%s\", value: \"%s\"", pair.first.GetString(), redacted.c_str());
}
```

校验失败时仅输出长度等非敏感信息：

```cpp
HIXL_LOGE(FAILED, "[TlsContext] key_pem is too large, size:%zu bytes, max:%d bytes", key_pem.size(), INT_MAX);
```

### 4.2 禁止记录个人信息

- 姓名、手机号、邮箱、住址、身份证号、账号等真实个人信息不得输出。
- IP、端口、`fd`、设备ID等网络或设备排障上下文不属于个人信息，除非与个人身份绑定。
- 检视意见和报告中的个人信息证据同样使用 `[REDACTED]` 替换。

**错误示例**：

```cpp
HIXL_LOGI("user:%s, email:%s", user_name.c_str(), user_email.c_str());
```

**正确示例**：

```cpp
HIXL_LOGI("remote_ip:%s, port:%u, device_id:%u", remote_ip.c_str(), port, device_id);
```

## 5. 日志频率与性能规范

### 5.1 循环体内不得打印高频日志

- 正常循环体内不得打印INFO、WARNING、ERROR及 `HIXL_EVENT` 级别日志（`HIXL_EVENT` 会写入run log并可能回退为INFO）；异常日志应合并、聚合或限频输出，仅对失败项输出。
- 有界小集合且逐项具有明确诊断价值的日志，需在代码或检视中说明理由；DEBUG日志按上下文判断。
- 高频场景应输出汇总信息（如总数、失败数、首个错误、`omitted` 数量），而非逐项打印。

**错误示例**：

```cpp
for (const auto &route : routes_) {
  HIXL_LOGI("route:%s, state:%s", route.key.ToString().c_str(), RouteStateToString(route.state));
}
```

**正确示例**：

```cpp
// 聚合为一条有界摘要，必要时记录 omitted 数量
HIXL_EVENT("%s", summary_log.c_str());
```

### 5.2 重试循环不得重复打印底层错误

- 重试循环或递归重试中，不得每次尝试都直接打印同一底层错误。
- 应限次、限频、聚合后输出，或仅在最终失败时输出一次，并附带尝试次数、最后错误或首个错误。
- 有最大次数限制、限频、聚合或最终失败日志的重试实现可不报告。

**错误示例**：

```cpp
for (int attempt = 0; attempt < max_retry; ++attempt) {
  if (ret != SUCCESS) {
    HIXL_LOGE(FAILED, "connect failed, ret:%d", ret);
  }
}
```

**正确示例**：

```cpp
for (int attempt = 0; attempt < max_retry; ++attempt) {
  if (ret == SUCCESS) {
    break;
  }
  last_error = ret;
}
if (ret != SUCCESS) {
  HIXL_LOGE(FAILED, "Failed to connect after %d retries, last_error:%d", max_retry, last_error);
}
```

### 5.3 性能敏感数据面不得记录运行日志

- KV Cache传输等数据面或高频路径不得打印INFO、DEBUG，也不得使用 `HIXL_EVENT`；仅允许限频的错误日志。
- `HIXL_EVENT` 会无条件写入run log，并可能回退输出INFO，性能影响大于普通INFO，必须按运行日志同等约束。
- 控制面配置解析、初始化、选路等一次性流程的日志不受本条限制。

**错误示例**：

```cpp
// KV 传输数据面每次搬运
HIXL_LOGI("transfer op done, size:%zu bytes", len);
HIXL_EVENT("send done, size:%zu bytes", len);
```

**正确示例**：

```cpp
// 数据面不打印运行日志；失败时仅输出限频错误日志
```

### 5.4 生产或默认路径不得持续输出DEBUG

- DEBUG日志仅用于问题定位细节，不得承载关键业务结果，也不得在热点路径持续输出。
- 开启DEBUG级别时同样不得刷屏；关键信息应通过INFO、WARNING或ERROR输出。

**错误示例**：

```cpp
// 高频消息路径逐条输出
HIXL_LOGD("Send request, msg_type:%d, seq:%u", msg_type, seq);
```

**正确示例**：

```cpp
// 仅在定位问题的关键分支输出细节
HIXL_LOGD("Socket read returned EAGAIN/EINTR, retry, fd:%d, errno:%d", fd, saved_errno);
```

## 6. HIXL CHECK宏规范

### 6.1 外部参数校验与非本组件接口失败必须使用HIXL CHECK宏

- 外部参数校验、非本组件或系统接口调用失败时，必须优先使用 `HIXL_CHECK_NOTNULL`、`HIXL_CHK_BOOL_RET_STATUS`、`HIXL_CHK_STATUS_RET`、`HIXL_CHK_STATUS`、`HIXL_CHK_ACL_RET`、`HIXL_CHK_HCCL_RET` 以及 `LLM_*`、`ADXL_*` 对应CHECK宏；不得仅 `return` 或仅 `HIXL_LOGE` 而不上报错误。
- `HIXL_REPORT_ERR_MSG` 在 `PRODUCT_SIDE_DEVICE` 下为空属于预期行为。
- `HIXL_CHK_BOOL_RET_SPECIAL_STATUS` 与 `HIXL_CHK_BOOL_RET_WARN_STATUS` 不上报error msg，作为非错误早退或告警路径的例外，需在评审中确认合理性。
- 纯内部逻辑失败或不涉及错误上报的控制流可使用 `HIXL_LOGE` 配合返回；`ADXL_CHK_STATUS_RET` 对 `RESOURCE_EXHAUSTED` 的日志抑制为设计例外。

**错误示例**：

```cpp
if (client_desc == nullptr) {
  HIXL_LOGE(PARAM_INVALID, "client_desc is nullptr");
  return PARAM_INVALID;
}
```

**正确示例**：

```cpp
HIXL_CHECK_NOTNULL(client_desc);
```

系统调用失败：

```cpp
const int32_t ret = setsockopt(fd, SOL_SOCKET, SO_RCVTIMEO, &timeout, sizeof(timeout));
HIXL_CHK_BOOL_RET_STATUS(ret == 0, FAILED, "Call api:setsockopt failed, ret:%d, fd:%d, option:SO_RCVTIMEO, errno:%d, error_msg:%s",
                         ret, fd, errno, strerror(errno));
```

### 6.2 CHECK宏必须提供非空且可定位的错误描述

- CHECK宏的错误描述不得为空串、单 `.` 或无语义文案，必须包含关键参数、范围、API名称或返回码等定位信息。
- `HIXL_CHECK_NOTNULL` 等会自动生成基础文案，可接受；补充关键上下文更佳。
- 自动脚本当前允许部分CHECK宏省略文案，必须由人工或AI逐条确认；同时检查1.7的格式化参数匹配。

**错误示例**：

```cpp
HIXL_CHK_STATUS_RET(Connect(), "");
HIXL_CHK_STATUS_RET(Connect(), ".");
```

**正确示例**：

```cpp
HIXL_CHK_STATUS_RET(Connect(), "Failed to connect to peer, remote_ip:%s, port:%u", remote_ip.c_str(), port);
```

## 日志级别、宏与接口约定

| 宏/接口 | 最终级别或行为 | 使用场景 |
|---------|---------------|---------|
| `HIXL_LOGE(ERROR_CODE, fmt, ...)` | ERROR；无级别门控，始终输出；实际输出为 `[file:line][HIXL] <tid> <func>: ErrorNo: <ERROR_CODE> <fmt>` | 失败、中止或业务错误；必须带错误码与可定位文案 |
| `HIXL_LOGW(fmt, ...)` | WARN；受日志级别门控 | 不中止流程但需关注、降级、重试前告警 |
| `HIXL_LOGI(fmt, ...)` | INFO；受日志级别门控 | 关键正常流程、配置生效、状态变化；数据面禁用 |
| `HIXL_LOGD(fmt, ...)` | DEBUG；受日志级别门控 | 仅问题定位细节；不得承载关键业务信息 |
| `HIXL_EVENT(fmt, ...)` | 运行事件日志；无条件写入run log，并可能回退输出INFO | 配置解析、初始化、选路、生命周期等关键事件；数据面与循环禁用，不可替代普通INFO |
| `HIXL_RECORD(MODULE, LEVEL, fmt, ...)` | 底层统一记录；输出时自动拼接 `[file:line]` 前缀 | 仅供日志宏定义或包装实现，业务代码禁止直调 |
| `HIXL_REPORT_ERR_MSG(error_code_str, fmt, ...)` | 错误上报；`PRODUCT_SIDE_DEVICE` 下为空，`PRODUCT_SIDE_HOST` 下调用 `REPORT_INNER_ERR_MSG`；首参为字符串错误码（如 `"E19999"`） | 与错误日志配对上报；业务代码通常通过CHECK宏间接使用 |
| `HIXL_CHECK_NOTNULL(val, ...)` | 上报 + ERROR + 返回 `PARAM_INVALID` | 外部指针参数判空 |
| `HIXL_CHK_BOOL_RET_STATUS(expr, status, ...)` | 上报 + ERROR + 返回 `status` | 外部参数校验或条件早退 |
| `HIXL_CHK_STATUS_RET(expr, ...)` / `HIXL_CHK_STATUS(expr, ...)` | 上报 + ERROR + 返回或继续 | 内部 `Status` 链、非本组件接口返回值检查 |
| `HIXL_CHK_ACL_RET` / `HIXL_CHK_ACL` | 上报 + ERROR（注入ACL API名）+ 返回或继续；仅 `ACL_ERROR_RT_STREAM_SYNC_TIMEOUT` 映射为 `TIMEOUT`，其余ACL错误码转换为 `hixl::Status` | ACL接口调用；`HIXL_CHK_ACL_RET` 返回映射后的状态，`HIXL_CHK_ACL` 不返回 |
| `HIXL_CHK_HCCL_RET` / `HIXL_CHK_HCCL` | 上报 + ERROR（注入HCCL API名）+ 返回或继续；日志中记录原始HCCL错误码 | HCCL接口调用；`HIXL_CHK_HCCL_RET` 返回 `ConvertHcommErrorToStatus` 转换后的HIXL状态，`HIXL_CHK_HCCL` 不返回 |
| `HIXL_CHK_BOOL_RET_SPECIAL_STATUS(expr, status, ...)` | INFO + 返回，不报error msg | 成功、幂等跳过等非错误早退 |
| `HIXL_CHK_BOOL_RET_WARN_STATUS(expr, status, ...)` | WARN + 返回，不报error msg | 非致命、失败后可继续的告警路径，需评审确认 |
| `LLM_*` / `ADXL_*` 系列 | 映射到HIXL同名级别与上报行为 | `llm_datadist`、ADXL组件；`*_NOLOG` 仅做返回检查，不带日志，受3.1、6.1约束 |
| Python组件统一日志接口 | 按 `ASCEND_GLOBAL_LOG_LEVEL` 映射DEBUG/INFO/WARNING/ERROR | Python绑定与上层；禁止裸 `print` 承担运行时日志 |

## 判定尺度（防误报）

1. **总则**：只报告影响阅读、搜索、理解、排障或造成安全风险的问题；不报同义词替换、更地道措辞、大小写风格或句子长短，宁缺毋滥。
2. **只审运行时输出**：注释、文档示例、代码标识符、宏定义本身不按日志规则报告；能确认会被输出的错误文案变量按日志检查。
3. **代码标识符优先**：日志引用真实函数、方法、宏、类型、协议字段时保留源码拼写，不按自然语言词典纠错；无法确认时不报拼写问题。
4. **级别按宏完整展开判断**：外层名称类似INFO但最终落到ERROR宏时按ERROR判断；WARNING说 `failed`、DEBUG提 `exception` 正常；`error_code`、`errno`、`retry` 等字段或动作词不按子串误判。
5. **敏感信息**：仅出现 `password`、`token`、`key`、`secret` 等单词但未打印真实值时不报；必须实际打印真实值才报；证据中敏感值替换为 `[REDACTED]`。
6. **自定义打印**：C/C++ 核心业务中的 `printf`、`cout` 等一般按本规则报告；Python、示例与脚本为提示级别；单元测试诊断输出、项目自定义日志宏或包装函数定义及调用、公共CLI或管道协议输出不报；已报告中文或拼写问题时不再叠加。
7. **单位与魔鬼数字**：计数、下标、维度、层数、阈值、尺寸、批次、通道数、对齐位、端口、格式占位符、返回码变量不要求单位或含义说明；仅会造成量级误解的耗时、内存、带宽要求单位；仅写死且不查表无法理解的枚举值按魔鬼数字报告。
8. **错误描述、范围与配置**：一般操作、系统或资源失败说明对象或动作即可，不强制补当前值、期望值和错误码；仅明确表达越界、超限、范围非法或配置非法时才要求成对信息；占位符或变量名不算实际值。
9. **长度与换行**：仅在静态可确定超过1024字节或显式写入换行时报告；动态变量长度不可确定时不报。
10. **非业务ERROR、场景级别、循环与重试**：无法从源码确认业务影响、日志场景语义、循环是否正常或是否限频时不报或从宽；有最大次数、限频、聚合或最终失败日志的重试实现放过。
11. **ERROR与异常路径**：同一调用链已输出完整定位信息时可放过；正常早返回、可选分支、测试断言不适用；文件信息要求仅限文件、目录、配置或模型操作。
12. **格式化参数**：包装宏最终格式或参数类型无法确认时不报；多行调用必须读取完整参数后再判断，禁止仅凭grep单行定性；参数数量、顺序、类型问题按1.7与 `cpp-secure.md` 第11章核对，同一问题只报告一次。

## 与cpp-secure.md的关系

- [cpp-secure.md](cpp-secure.md) 第11章是LOG API内存安全与格式化安全的权威规则，覆盖空指针参数、参数数量与顺序、参数类型、已释放指针及类型对照表；本规范1.7规定日志检视中的占位符数量、顺序和类型要求，细节与类型对照沿用该章，严重性按本规范四级记录（`cpp-secure.md` 中的“高”对应本规范“严重”）。
- `cpp-secure.md` 12.1约束源码硬编码敏感信息，本规范4.1约束日志明文输出，两者互补。
- 同一问题不重复报告：日志格式化参数数量、顺序、类型问题统一按本规范1.7记录，并在证据中关联 `cpp-secure.md` 第11章对应条款；空指针、已释放指针等内存安全问题按 `cpp-secure.md` 报告；日志内容、级别、单位、定位信息、敏感与性能按本规范报告。

## 检查与扫描要求

### 自动检查

- 提交前由 `pre-commit` 的 `log-spec-check` 对改动的C/C++ 文件执行 `python3 scripts/check_log_spec.py`；也可手动运行：

```bash
python3 scripts/check_log_spec.py <changed-files>
```

- 脚本当前可自动检查已登记宏的实参数量、格式转换合法性、占位符总数、格式串非ASCII文本或标点、`PRI*` 宏、多行与字符串拼接、`*_NOLOG` 多余参数。
- 脚本不检查格式化参数类型与顺序、1024字节长度与换行、CHECK空文案以及全部语义规则；上述项必须人工或AI逐条扫描。

### 开发与检视扫描清单

1. **扫描范围**：仅扫描本次新增或修改代码中的日志、错误上报与日志辅助函数；存量未改动行不追溯。新增或修改代码必须满足本规范。
2. **异常与错误路径**：逐条检查错误返回、异常、失败状态和清理失败路径是否有日志；错误描述、失败对象、关键参数、返回码或 `errno`、合法范围或期望值是否齐全；是否使用对应CHECK宏并上报错误。
3. **级别与价值**：逐条检查INFO、WARNING、ERROR、EVENT的最终展开级别是否匹配场景，是否包含跨级别词，是否存在非业务错误滥用ERROR，DEBUG/INFO是否具备定位价值。
4. **循环、重试与数据面**：是否存在循环内INFO及以上日志、重试重复打印底层错误、数据面打印INFO/EVENT/DEBUG；是否具备最大次数、限频、聚合或最终失败日志。
5. **敏感与个人信息**：是否打印真实密钥、token、私钥、密码或姓名、邮箱、手机号等；脱敏是否覆盖所有分支；检视证据是否已替换为 `[REDACTED]`。
6. **文案与格式**：中文、全角字符、拼写、语法、未知缩写、魔鬼数字、单位、占位符数量/顺序/类型、单条是否不超过1024字节且无换行；多行调用已读取完整参数。
7. **宏与接口**：是否绕过统一日志宏（`printf`、`cout`、直调 `HIXL_RECORD` 等）；`HIXL_EVENT` 是否被当作普通INFO滥用；`SPECIAL_STATUS`、`WARN_STATUS` 等例外是否合理。
8. **安全细节**：结合 `cpp-secure.md` 11.1～11.4确认空指针、已释放指针、参数数量、顺序与类型安全。

代码检视报告应在“日志与文档规范检查”章节列出本次扫描范围（diff文件）、自动检查结果与逐组规则结论；发现问题的，按规范编号记录严重级别、文件行号、证据与修复建议。

## 原日志规则编号映射

原 `docs_specification.md` 第1章日志规则1.1～1.11已迁移并细化到本规范，历史检视报告和PR记录可按以下映射对照：

| 原编号 | 原规则 | 新编号 |
|-------|-------|-------|
| 1.1 | 失败必须打印错误描述与关键信息 | 3.1、3.2、3.4 |
| 1.2 | 非本组件接口失败打印API、错误码与参数 | 3.3 |
| 1.3 | 外部参数校验与非本组件接口失败使用HIXL CHECK宏 | 6.1、6.2 |
| 1.4 | 日志全部使用英文 | 1.1 |
| 1.5 | 无语法拼写错误、避免自创缩写 | 1.2、1.3 |
| 1.6 | 度量信息加单位 | 1.5 |
| 1.7 | 不得明文记录敏感信息 | 4.1 |
| 1.8 | 不得携带个人信息 | 4.2 |
| 1.9 | 性能敏感流程不记run日志、生产不持续DEBUG | 5.3、5.4 |
| 1.10 | 避免高频循环体重复打印错误日志 | 5.1、5.2 |
| 1.11 | 单条日志不超过1024字符 | 1.6（按UTF-8字节计并禁止换行） |

原第2章文档规范已迁移并重构至[文档规范](docs_specification.md)（补充文档结构、中英文同步、API/README一致性与变更联动等条款）。严重级别已统一为致命、严重、一般、提示四级；原“中”级规则中涉及定位信息、单位、循环与性能的条目按本规范重新定级。

## 参考

- [CANN社区日志通用检视规则（cannbot-skills）](https://gitcode.com/cann/cannbot-skills/blob/master/infra/log-common-review/references/log-rules.md)
- [CANN日志评估规则（openskills）](https://gitcode.com/cann-tools/openskills/blob/main/cann-log-evaluation/references/log-rules.md)
- [HIXL C++ 安全规范](cpp-secure.md) 第11章、12.1
- [HIXL文档规范](docs_specification.md)
- [提交前检查指引](../precommit_guide.md)
