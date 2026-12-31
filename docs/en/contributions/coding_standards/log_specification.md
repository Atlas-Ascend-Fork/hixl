# HIXL Logging Specification

> **Applicable Scenarios**: This specification applies to logs, error reports, and runtime event logs output by runtime code in the HIXL repository, including unified logging macros such as `HIXL_LOG*`, `HIXL_EVENT`, `HIXL_CHK_*`, `LLM_*`, and `ADXL_*`, as well as Python logging interfaces. When new or modified code involves logging, development and code review must comply with this specification and scan item by item; for Markdown documentation writing specifications, see [Documentation Specification](docs_specification.md).

## Rule List

| Rule No. | Rule Name | Category | Severity | Check Method |
|---------|---------|------|---------|---------|
| 1.1 | Use English for all log messages | Readability | High | Auto+AI |
| 1.2 | Correct spelling and grammar | Readability | Medium | AI |
| 1.3 | Do not use unknown or self-invented abbreviations | Readability | Medium | AI |
| 1.4 | Do not use magic numbers | Readability | Medium | AI |
| 1.5 | Specify units for measurement information | Readability | High | AI |
| 1.6 | A single log entry must not exceed 1024 bytes and must not contain line breaks | Readability | Medium | AI |
| 1.7 | Format placeholders must match arguments | Readability/Security | High | Auto+AI |
| 2.1 | Log level matches scenario | Locatability | High | AI |
| 2.2 | INFO logs must not contain cross-level error words | Locatability | High | AI |
| 2.3 | Do not abuse ERROR for non-business errors | Locatability | Fatal | AI |
| 2.4 | DEBUG/INFO logs must provide diagnostic value | Effectiveness | Low | AI |
| 2.5 | Use unified logging interfaces and macros | Effectiveness | Medium | AI |
| 3.1 | Exception paths must have logs | Locatability | High | AI |
| 3.2 | Failure logs must contain error descriptions and key information | Locatability | High | AI |
| 3.3 | External API or system call failures must log API, return code, and key parameters | Locatability | High | AI |
| 3.4 | Out-of-range errors must give the current value and valid range | Locatability | High | AI |
| 3.5 | Configuration errors must give the erroneous item, value, and expected value | Locatability | High | AI |
| 3.6 | Parameter comparison logs must contain complete comparison parameters | Locatability | High | AI |
| 3.7 | File-related errors must output the file name or path | Locatability | High | AI |
| 4.1 | Do not log sensitive information in plaintext | Security & Compliance | Fatal | AI |
| 4.2 | Do not log personal information | Security & Compliance | Fatal | AI |
| 5.1 | Do not print high-frequency logs inside loops | Effectiveness | High | AI |
| 5.2 | Retry loops must not repeatedly print underlying errors | Effectiveness | High | AI |
| 5.3 | Performance-sensitive data paths must not log runtime logs | Effectiveness | High | AI |
| 5.4 | Production or default paths must not continuously output DEBUG | Effectiveness | Medium | AI |
| 6.1 | External parameter validation and non-component interface failures must use HIXL CHECK macros | Locatability/Security | High | AI |
| 6.2 | CHECK macros must provide a non-empty, locatable error description | Locatability | High | AI |

**Severity levels**:

- **Fatal**: A security or compliance red line, or an issue that directly misleads troubleshooting and causes serious incidents.
- **High**: Misleads log readers, makes logs unsearchable or untraceable, or has a significant performance impact.
- **Medium**: Logs are readable but non-standard, affecting maintainability.
- **Low**: Suggestions for improving readability or maintainability.

Code review severity mapping: Fatal → Critical, High → High, Medium → Medium, Low → Low.

**Check methods**:

- **Auto**: Can be determined automatically by `scripts/check_log_spec.py`.
- **Auto+AI**: The script covers part of the checks; the rest require manual or AI item-by-item scanning with context.
- **AI**: Requires manual or AI item-by-item judgment with context.

## 1. Log Message and Formatting Specifications

### 1.1 Use English for all log messages

- Log messages must be in English; Chinese characters, Chinese punctuation, and full-width characters must not appear, and Pinyin must not be used in place of English.
- Domain terms and common abbreviations keep their standard English forms (such as `HCCS`, `RDMA`, `ACK`, `timeout`, and `socket`).
- Only the actually output log messages are checked; code comments, documentation, identifiers, and macro definitions themselves are not subject to this rule.

**Incorrect example**:

```cpp
HIXL_LOGE(PARAM_INVALID, "Invalid parameter, port=%u", port);
```

**Correct example**:

```cpp
HIXL_LOGE(PARAM_INVALID, "Invalid listen_port:%u, expected range [%u, %u]", port, kMinPort, kMaxPort);
```

### 1.2 Correct spelling and grammar

- Log messages must not contain English word spelling errors or grammar errors; expressions must be complete, accurate, and unambiguous.
- Real function names, method names, macro names, type names, protocol fields, and other code identifiers referenced in logs keep their source spelling and are not corrected against a natural-language dictionary.
- Report only definite spelling or grammar errors; do not report synonym substitutions, wording style, or non-idiomatic expressions.

**Incorrect example**:

```cpp
HIXL_LOGE(FAILED, "scale shape is not support");
```

**Correct example**:

```cpp
HIXL_LOGE(FAILED, "scale shape is not supported");
```

### 1.3 Do not use unknown or self-invented abbreviations

- Use only common, industry-searchable English abbreviations in logs; abbreviations for companies, departments, projects, or internal code names must not be used.
- Abbreviations with clear meanings, such as operator names, algorithm names, tensor dimensions, and communication protocols, may be used normally.

**Incorrect example**:

```cpp
HIXL_LOGI("send to hccp acc ok");
```

**Correct example**:

```cpp
HIXL_LOGI("[HixlClient] use roce_config.retry_cnt=%u", retry_cnt_);
```

### 1.4 Do not use magic numbers

- Hard-coded status codes, enumeration values, type values, etc., in logs whose meaning cannot be understood without looking up a table should be output as readable strings or accompanied by an explanation of their meaning.
- Return code variables, status variables, thresholds, sizes, batches, channel counts, alignment bits, ports, and counts are not considered magic numbers.

**Incorrect example**:

```cpp
HIXL_LOGI("route state:%d", static_cast<int32_t>(route.state));
```

**Correct example**:

```cpp
HIXL_LOGI("route state:%s", RouteStateToString(route.state));
```

### 1.5 Specify units for measurement information

- Measurement values such as elapsed time, memory size, bandwidth, and frequency that may cause magnitude misunderstanding must specify units, and the unit must be consistent with the meaning of the actual value.
- Counts, indices, dimensions, layer counts, ports, headers, and other values without unit semantics are not required to carry units.

**Incorrect example**:

```cpp
HIXL_LOGI("Disconnect timeout:%d", timeout_in_millis);
HIXL_LOGI("Transfer size:%zu", size);
```

**Correct example**:

```cpp
HIXL_LOGI("Disconnect timeout:%d ms", timeout_in_millis);
HIXL_LOGI("Transfer size:%zu bytes", size);
```

### 1.6 A single log entry must not exceed 1024 bytes and must not contain line breaks

- A single log entry must not exceed 1024 bytes in UTF-8 encoding, and log messages must not contain line break characters such as `\n` and `\r`.
- Overlong content (such as command output, batch configurations, and route lists) should be aggregated, summarized, or truncated before output; the truncation budget should include the prefix and suffix, and the `omitted` count or original length should be recorded.
- Report only when the source code can statically determine that the message is too long or explicitly writes a line break; for scenarios where the dynamic length cannot be determined, developers must ensure compliance within their budget.

**Incorrect example**:

```cpp
HIXL_LOGI("cmd output:\n%s", full_output.c_str());
```

**Correct example**:

```cpp
HIXL_LOGI("[DefaultUrmaAdminExec] output length: %zu bytes", output.size());
```

For batch content, refer to the approach of `RouteGroup::DumpAll`: concatenate the summary within a 1024-byte budget, reserve a truncation suffix, and record the `omitted` count and end with `...` when overlong.

### 1.7 Format placeholders must match arguments

- The count, order, and types of format placeholders must match the actual arguments; `*` width or precision consumes one argument, and `%%` consumes none.
- Multi-line calls, string concatenations, and nested macros must be parsed as a whole after reading the complete call; do not judge based on a single grep line. Do not report when the final format of a wrapper macro cannot be confirmed.
- For security details such as pointer validity of arguments and the type mapping table, see Chapter 11 of [cpp-secure.md](cpp-secure.md); this specification does not duplicate them.
- `*_NOLOG` macros must not be passed redundant log arguments.

**Incorrect example**:

```cpp
HIXL_LOGI("local_engine:%s, remote_engine:%s, timeout:%d ms", local_engine.c_str(), remote_engine.c_str());
```

**Correct example**:

```cpp
HIXL_LOGI("local_engine:%s, remote_engine:%s, timeout:%d ms", local_engine.c_str(), remote_engine.c_str(),
          timeout_in_millis);
```

## 2. Log Level and Value Specifications

### 2.1 Log level matches scenario

- **ERROR**: Process abort, interface or task failure, resource creation failure, and invariant violation; at least state the failed object and action, and supplement the error description, key context, return code/error code, range, or expected value according to the applicable requirements in 3.2–3.5.
- **WARNING**: Does not affect the final result but requires attention, such as degradation, warning before retry, cleanup failure, idempotent skip, configuration fallback, and continuing after a non-fatal system call failure.
- **INFO / EVENT**: Key normal flows, configuration taking effect, state transitions, initialization completion, routing decisions, and other runtime events; must not be used on data paths or in high-frequency loops.
- **DEBUG**: Only for troubleshooting details, such as retry reasons, internal state, and detailed parameters; must not carry key business information.
- Do not report when the log scenario cannot be confirmed from the source code, and do not force changes to the original wording.

**Incorrect example**:

```cpp
HIXL_LOGI("Init engine failed, return");
return FAILED;
```

**Correct example**:

```cpp
HIXL_LOGE(FAILED, "Failed to initialize engine, ret:%u", ret);
```

Use WARNING when the context can continue running:

```cpp
HIXL_LOGW("[HixlServer] Call ctx_.SetCurrentContext() failed, ret:%u, msg type:%d", static_cast<uint32_t>(ctx_status),
          static_cast<int32_t>(msg->msg_type));
```

### 2.2 INFO logs must not contain cross-level error words

- Logs whose final expanded level is INFO must not contain cross-level error words such as `error`, `fail`, `failure`, `warning`, `warn`, `debug`, and `fatal` in their messages.
- WARNING logs describing `failed` and DEBUG logs describing `exception` are normal semantics; ordinary negations such as `not found`, `unable to`, `cannot`, and `not get` are not cross-level words.
- Field names or action words such as `error_code`, `errno`, and `retry` must not be misjudged by substring matching; the level is judged by the final level after the macro is fully expanded.

**Incorrect example**:

```cpp
HIXL_LOGI("connect failed, ret:%d", ret);
```

**Correct example**:

```cpp
HIXL_LOGI("Start parsing options, total options count: %zu", options.size());
```

### 2.3 Do not abuse ERROR for non-business errors

- Internal errors that do not affect the business flow, are ignored by upper layers, or allow continued operation must not use ERROR; use WARNING at most.
- `HIXL_LOGE` has no level gating and outputs a log on every call; abusing ERROR pollutes root cause analysis.
- Report only when the source code context confirms that the error does not affect the business flow and is recoverable or ignored; do not report when the business impact cannot be confirmed. An ERROR that causes an interface to return failure is a correct use.

**Incorrect example**:

```cpp
HIXL_LOGE(FAILED, "Free device memory failed, dev_id:%u", dev_id);
```

**Correct example**:

```cpp
HIXL_LOGW("[HixlServer] Call ctx_.SetCurrentContext() failed, ret:%u, msg type:%d", static_cast<uint32_t>(ctx_status),
          static_cast<int32_t>(msg->msg_type));
```

Non-error early exits such as idempotent skips may use:

```cpp
HIXL_CHK_BOOL_RET_SPECIAL_STATUS(engine_->IsInitialized(), SUCCESS, "Already initialized");
```

### 2.4 DEBUG/INFO logs must provide diagnostic value

- DEBUG/INFO logs should contain state changes, objects, key parameters, results, or diagnostic clues; fixed messages without context are prohibited.
- Do not report merely because a sentence is short, plain, or lacks a subject; short sentences that contain an object or parameter still provide diagnostic value.

**Incorrect example**:

```cpp
HIXL_LOGI("enter");
HIXL_LOGI("done");
```

**Correct example**:

```cpp
HIXL_LOGD("Socket read completed, size:%zu bytes, fd:%d", len, fd);
```

### 2.5 Use unified logging interfaces and macros

- Business logs must use HIXL unified logging macros such as `HIXL_LOG*`, `HIXL_EVENT`, and `HIXL_CHK_*`, or the corresponding wrappers `LLM_*` and `ADXL_*`; Python runtime logs must use the component's unified logging interface.
- Business call sites must not use `printf`, `fprintf`, `std::cout`, `std::cerr`, Python `print`, or `console.log` for runtime logging, status, or debug output; directly calling `HIXL_RECORD`, `acllogRecord`, or `DlogRecord` is prohibited.
- Log macro definitions and wrapper implementations, unit test diagnostic output, and public CLI or pipeline protocol output are not applicable; non-runtime logs in examples and scripts are handled at the Low (advisory) level.
- When a more specific issue such as 1.1 or 1.2 has already been hit, do not additionally report this rule.

**Incorrect example**:

```cpp
printf("[Hixl] init failed\n");
```

**Correct example**:

```cpp
HIXL_LOGI("[HixlClient] use HCCL_RDMA_RETRY_CNT=%u", retry_cnt_);
```

## 3. Error Localization Information Specifications

### 3.1 Exception paths must have logs

- Exception paths such as error returns, exception throws, failure status settings, and resource cleanup failures must output locatable logs; silent returns or swallowed errors are prohibited.
- Normal early returns, optional branches, and test assertions are not applicable.
- `ADXL_CHK_STATUS_RET` suppressing logs for `RESOURCE_EXHAUSTED` via `NeedErrorLog` is a design exception.
- Paths returned through CHECK macros that output ERROR logs (`HIXL_CHK_STATUS_RET`, `HIXL_CHK_STATUS`, `HIXL_CHK_BOOL_RET_STATUS`, `HIXL_CHK_ACL_RET`, `HIXL_CHK_ACL`, `HIXL_CHK_HCCL_RET`, `HIXL_CHK_HCCL`, and `HIXL_CHECK_NOTNULL`) are considered covered; paths suppressed by `HIXL_CHK_BOOL_RET_SPECIAL_STATUS`, `HIXL_CHK_BOOL_RET_WARN_STATUS`, `LLM_*_NOLOG`, and `ADXL_*`, as well as paths where error reporting is empty under `PRODUCT_SIDE_DEVICE`, still require manual confirmation of exception logs.

**Incorrect example**:

```cpp
llm::IpInfo llm_ip_info;
auto ret = llm::LLMUtils::IpToInt(ip_info.ip.GetString(), llm_ip_info.ip);
if (ret != SUCCESS) {
  return ret;
}
```

**Correct example**:

```cpp
llm::IpInfo llm_ip_info;
auto ret = llm::LLMUtils::IpToInt(ip_info.ip.GetString(), llm_ip_info.ip);
if (ret != SUCCESS) {
  HIXL_LOGE(ret, "Failed to convert ip:%s to an integer", ip_info.ip.GetString());
  return ret;
}
```

### 3.2 Failure logs must contain error descriptions and key information

- Failure logs must state the failed object, the action performed, and the specific reason or key context; generic words such as `failed`, `error occurred`, and `exception` alone are prohibited.
- ERROR logs should contain the failed object, key inputs, return value or error code, and reason (supplemented according to the applicable items in 3.3–3.5); when the same call chain has already output complete localization information and can be correlated, repetition is not required.
- For general operation, system, or resource failures, stating the object or action is sufficient; the current value, expected value, and error code are not mandatory; out-of-range or configuration errors are supplemented per 3.4 and 3.5, and external API failures per 3.3.

**Incorrect example**:

```cpp
HIXL_CHK_STATUS_RET(GetHccnOutput(...), "Getting hccn output failed.");
```

**Correct example**:

```cpp
HIXL_CHK_STATUS_RET(GetHccnOutput(...), "Failed to get hccn_tool output, phy_device_id:%u, query:%s", phy_device_id,
                    query);
```

### 3.3 External API or system call failures must log API, return code, and key parameters

- When a non-component interface call fails, the external API name, return code or `errno`/`strerror`, and key input parameters must be logged.
- External interfaces include but are not limited to `HCCL`, `ACL`, `DSMI`, `DCMI`, `HCOMM`, `securec`, JSON libraries, dynamic library loading, and system calls such as `socket`, `poll`, `read`, `write`, and `open`.
- For interfaces with dedicated CHECK macros, prefer the macro (the macro injects the API name and reports the error), and then supplement key parameters in the message; do not report repeatedly when the same call chain has already output the complete API, return code, and parameters.

**Incorrect example**:

```cpp
HIXL_LOGE(FAILED, "Failed to set device.");
```

**Correct example**:

```cpp
HIXL_LOGE(FAILED, "Call api:aclrtSetDevice failed, ret:%d, device_id:%d", ret, device_id);
```

When using macros such as `HIXL_CHK_ACL_RET` and `HIXL_CHK_HCCL_RET`, the macro already injects `Call acl api:...` or `Call hccl api:...`; just supplement the key parameters:

```cpp
HIXL_CHK_ACL_RET(aclrtSetDevice(device_id), "device_id:%d", device_id);
```

### 3.4 Out-of-range errors must give the current value and valid range

- When a log explicitly expresses out-of-bounds, exceeding a limit, invalid range, or unsatisfied constraints, it must output both the current value and the valid range or constraint condition.
- Placeholders or variable names do not count as actual values; when the specific range cannot be confirmed, a constraint expression may be given.
- Check only when the log semantics clearly indicate out-of-range or invalid range; general failures do not require supplementing the range.

**Incorrect example**:

```cpp
HIXL_CHK_BOOL_RET_STATUS(phy_device_id >= 0, PARAM_INVALID, "Invalid phy_device_id:%d", phy_device_id);
```

**Correct example**:

```cpp
HIXL_CHK_BOOL_RET_STATUS(phy_device_id >= 0, PARAM_INVALID, "Invalid phy_device_id:%d, expected phy_device_id >= 0",
                         phy_device_id);
HIXL_CHK_BOOL_RET_STATUS(port >= kMinPort && port <= kMaxPort, PARAM_INVALID,
                         "Invalid listen_port:%u, valid range is [%u, %u]", port, kMinPort, kMaxPort);
```

### 3.5 Configuration errors must give the erroneous item, value, and expected value

- When a configuration item is invalid, the log must give the erroneous configuration item or value, as well as the expected value or valid range.
- General configuration loading failures do not require supplementing irrelevant information; for sensitive configuration items, output redacted values; plaintext keys are prohibited.

**Incorrect example**:

```cpp
HIXL_LOGE(PARAM_INVALID, "Invalid config");
```

**Correct example**:

```cpp
HIXL_LOGE(PARAM_INVALID, "Invalid config key:%s, value:%d, expected value in [%d, %d]", key, value, kMinValue,
          kMaxValue);
```

Sensitive configuration items must output redacted values per 4.1; examples must not use plaintext.

### 3.6 Parameter comparison logs must contain complete comparison parameters

- When a log records a parameter comparison result, it should include the current value, expected value, or key parameters that actually participate in the comparison and are meaningful for localization.
- Local variables unrelated to the comparison are not required to be printed.

**Incorrect example**:

```cpp
HIXL_LOGE(FAILED, "version mismatch");
```

**Correct example**:

```cpp
HIXL_LOGE(FAILED, "Version mismatch, local:%s, remote:%s, expected:%s", local_version.c_str(), remote_version.c_str(),
          expected_version.c_str());
```

### 3.7 File-related errors must output the file name or path

- When file, directory, configuration, or model operations fail, the log must output the file name or path, and it must be confirmable from the source code that the path or file name enters the log.
- Applicable only to file-type operation scenarios; when the output path is too long, truncate or use a summary per 1.6, but retain locatable information.

**Incorrect example**:

```cpp
HIXL_LOGE(FAILED, "Failed to open config");
```

**Correct example**:

```cpp
HIXL_CHK_BOOL_RET_STATUS(fd >= 0, PARAM_INVALID,
                         "Call api:open failed, path:%s, flags:%d, ret:%d, errno:%d, error:%s", resolved_path,
                         kOpenFlags, fd, errno, strerror(errno));
```

## 4. Security and Compliance Specifications

### 4.1 Do not log sensitive information in plaintext

- Real values of sensitive information such as passwords, keys, tokens, private keys/PEM, credentials, and certificates must not be output in plaintext.
- Report only when the log actually prints a real sensitive value; when only words such as `password`, `token`, `key`, and `secret` appear in the log without outputting real values, do not report; hard-coded sensitive information in source code is reported per [cpp-secure.md](cpp-secure.md) 12.1.
- Sensitive configurations should output redacted values, such as `<redacted>`, length, or fingerprint; for hard-coded sensitive information in source code, see also [cpp-secure.md](cpp-secure.md) 12.1.
- Sensitive evidence in review comments and reports must be replaced with `[REDACTED]`; no output may contain original sensitive values.

**Incorrect example**:

```cpp
// Incorrect: value may contain plaintext tls_config.key_pem
for (const auto &pair : options) {
  HIXL_LOGD("  option key: \"%s\", value: \"%s\"", pair.first.GetString(), pair.second.GetString());
}
```

**Correct example**:

```cpp
// Illustrative: located in HixlOptions::Parse; RedactOptionValue is an internal helper in hixl_options.cc
HIXL_LOGI("Start parsing options, total options count: %zu", options.size());
for (const auto &pair : options) {
  const std::string redacted = RedactOptionValue(pair.first.GetString(), pair.second.GetString());
  HIXL_LOGI("  option key: \"%s\", value: \"%s\"", pair.first.GetString(), redacted.c_str());
}
```

When validation fails, output only non-sensitive information such as the length:

```cpp
HIXL_LOGE(FAILED, "[TlsContext] key_pem is too large, size:%zu bytes, max:%d bytes", key_pem.size(), INT_MAX);
```

### 4.2 Do not log personal information

- Real personal information such as names, phone numbers, email addresses, home addresses, ID numbers, and account names must not be output.
- Network or device troubleshooting context such as IP addresses, ports, `fd`, and device IDs is not personal information unless bound to a personal identity.
- Personal information evidence in review comments and reports is likewise replaced with `[REDACTED]`.

**Incorrect example**:

```cpp
HIXL_LOGI("user:%s, email:%s", user_name.c_str(), user_email.c_str());
```

**Correct example**:

```cpp
HIXL_LOGI("remote_ip:%s, port:%u, device_id:%u", remote_ip.c_str(), port, device_id);
```

## 5. Log Frequency and Performance Specifications

### 5.1 Do not print high-frequency logs inside loops

- Normal loop bodies must not print INFO, WARNING, ERROR, or `HIXL_EVENT` level logs (`HIXL_EVENT` writes to the run log and may fall back to INFO); exception logs should be merged, aggregated, or rate-limited, and output only for failed items.
- Logs for bounded small collections where each item has clear diagnostic value require justification in code or review; DEBUG logs are judged by context.
- High-frequency scenarios should output summary information (such as total count, failure count, first error, and `omitted` count) rather than printing item by item.

**Incorrect example**:

```cpp
for (const auto &route : routes_) {
  HIXL_LOGI("route:%s, state:%s", route.key.ToString().c_str(), RouteStateToString(route.state));
}
```

**Correct example**:

```cpp
// Aggregate into a single bounded summary; record the omitted count if necessary
HIXL_EVENT("%s", summary_log.c_str());
```

### 5.2 Retry loops must not repeatedly print underlying errors

- In retry loops or recursive retries, the same underlying error must not be printed directly on every attempt.
- Output should be count-limited, rate-limited, or aggregated, or printed only once on final failure, with the number of attempts and the last error or first error.
- Retry implementations with a maximum attempt limit, rate limiting, aggregation, or a final failure log need not be reported.

**Incorrect example**:

```cpp
for (int attempt = 0; attempt < max_retry; ++attempt) {
  if (ret != SUCCESS) {
    HIXL_LOGE(FAILED, "connect failed, ret:%d", ret);
  }
}
```

**Correct example**:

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

### 5.3 Performance-sensitive data paths must not log runtime logs

- Data paths or high-frequency paths such as KV Cache transfer must not print INFO or DEBUG, nor use `HIXL_EVENT`; only rate-limited error logs are allowed.
- `HIXL_EVENT` unconditionally writes to the run log and may fall back to outputting INFO; its performance impact is greater than ordinary INFO, so it must be subject to the same constraints as runtime logs.
- Logs in one-time control-plane flows such as configuration parsing, initialization, and route selection are not subject to this rule.

**Incorrect example**:

```cpp
// Every transfer on the KV transfer data path
HIXL_LOGI("transfer op done, size:%zu bytes", len);
HIXL_EVENT("send done, size:%zu bytes", len);
```

**Correct example**:

```cpp
// The data path does not print runtime logs; on failure, output only rate-limited error logs
```

### 5.4 Production or default paths must not continuously output DEBUG

- DEBUG logs are only for troubleshooting details; they must not carry key business results, nor be continuously output on hot paths.
- When DEBUG level is enabled, log flooding is likewise prohibited; key information should be output via INFO, WARNING, or ERROR.

**Incorrect example**:

```cpp
// Output item by item on a high-frequency message path
HIXL_LOGD("Send request, msg_type:%d, seq:%u", msg_type, seq);
```

**Correct example**:

```cpp
// Output details only on key branches for troubleshooting
HIXL_LOGD("Socket read returned EAGAIN/EINTR, retry, fd:%d, errno:%d", fd, saved_errno);
```

## 6. HIXL CHECK Macro Specifications

### 6.1 External parameter validation and non-component interface failures must use HIXL CHECK macros

- For external parameter validation and non-component or system interface call failures, prefer `HIXL_CHECK_NOTNULL`, `HIXL_CHK_BOOL_RET_STATUS`, `HIXL_CHK_STATUS_RET`, `HIXL_CHK_STATUS`, `HIXL_CHK_ACL_RET`, `HIXL_CHK_HCCL_RET`, and the corresponding CHECK macros of `LLM_*` and `ADXL_*`; do not merely `return` or merely `HIXL_LOGE` without reporting the error.
- `HIXL_REPORT_ERR_MSG` being empty under `PRODUCT_SIDE_DEVICE` is expected behavior.
- `HIXL_CHK_BOOL_RET_SPECIAL_STATUS` and `HIXL_CHK_BOOL_RET_WARN_STATUS` do not report error msg; as exceptions for non-error early exits or warning paths, their reasonableness must be confirmed in review.
- Pure internal logic failures or control flow not involving error reporting may use `HIXL_LOGE` together with a return; `ADXL_CHK_STATUS_RET` suppressing logs for `RESOURCE_EXHAUSTED` is a design exception.

**Incorrect example**:

```cpp
if (client_desc == nullptr) {
  HIXL_LOGE(PARAM_INVALID, "client_desc is nullptr");
  return PARAM_INVALID;
}
```

**Correct example**:

```cpp
HIXL_CHECK_NOTNULL(client_desc);
```

System call failure:

```cpp
const int32_t ret = setsockopt(fd, SOL_SOCKET, SO_RCVTIMEO, &timeout, sizeof(timeout));
HIXL_CHK_BOOL_RET_STATUS(ret == 0, FAILED, "Call api:setsockopt failed, ret:%d, fd:%d, option:SO_RCVTIMEO, errno:%d, error_msg:%s",
                         ret, fd, errno, strerror(errno));
```

### 6.2 CHECK macros must provide a non-empty, locatable error description

- The error description of a CHECK macro must not be an empty string, a single `.`, or a meaningless message; it must contain localization information such as key parameters, ranges, API names, or return codes.
- `HIXL_CHECK_NOTNULL` and similar macros generate a basic message automatically, which is acceptable; supplementing key context is better.
- Automated scripts currently allow some CHECK macros to omit the message, which must be confirmed item by item manually or by AI; also check the format argument matching in 1.7.

**Incorrect example**:

```cpp
HIXL_CHK_STATUS_RET(Connect(), "");
HIXL_CHK_STATUS_RET(Connect(), ".");
```

**Correct example**:

```cpp
HIXL_CHK_STATUS_RET(Connect(), "Failed to connect to peer, remote_ip:%s, port:%u", remote_ip.c_str(), port);
```

## Log Level, Macro, and Interface Conventions

| Macro/Interface | Final Level or Behavior | Usage Scenario |
|---------|---------------|---------|
| `HIXL_LOGE(ERROR_CODE, fmt, ...)` | ERROR; no level gating, always outputs; actual output is `[file:line][HIXL] <tid> <func>: ErrorNo: <ERROR_CODE> <fmt>` | Failures, aborts, or business errors; must include an error code and a locatable message |
| `HIXL_LOGW(fmt, ...)` | WARN; gated by log level | Does not abort the flow but requires attention, degradation, warning before retry |
| `HIXL_LOGI(fmt, ...)` | INFO; gated by log level | Key normal flows, configuration taking effect, state changes; prohibited on data paths |
| `HIXL_LOGD(fmt, ...)` | DEBUG; gated by log level | Only troubleshooting details; must not carry key business information |
| `HIXL_EVENT(fmt, ...)` | Runtime event log; unconditionally writes to the run log and may fall back to outputting INFO | Key events such as configuration parsing, initialization, route selection, and lifecycle; prohibited on data paths and in loops, and cannot replace ordinary INFO |
| `HIXL_RECORD(MODULE, LEVEL, fmt, ...)` | Low-level unified recording; automatically prepends `[file:line]` on output | Only for log macro definitions or wrapper implementations; direct calls in business code are prohibited |
| `HIXL_REPORT_ERR_MSG(error_code_str, fmt, ...)` | Error reporting; empty under `PRODUCT_SIDE_DEVICE`, calls `REPORT_INNER_ERR_MSG` under `PRODUCT_SIDE_HOST`; the first parameter is a string error code (such as `"E19999"`) | Paired with error logs for reporting; business code usually uses it indirectly through CHECK macros |
| `HIXL_CHECK_NOTNULL(val, ...)` | Report + ERROR + return `PARAM_INVALID` | Null check for external pointer parameters |
| `HIXL_CHK_BOOL_RET_STATUS(expr, status, ...)` | Report + ERROR + return `status` | External parameter validation or conditional early exit |
| `HIXL_CHK_STATUS_RET(expr, ...)` / `HIXL_CHK_STATUS(expr, ...)` | Report + ERROR + return or continue | Internal `Status` chain, return value check for non-component interfaces |
| `HIXL_CHK_ACL_RET` / `HIXL_CHK_ACL` | Report + ERROR (injects ACL API name) + return or continue; only `ACL_ERROR_RT_STREAM_SYNC_TIMEOUT` maps to `TIMEOUT`, and other ACL error codes are converted to `hixl::Status` | ACL API calls; `HIXL_CHK_ACL_RET` returns the mapped status, `HIXL_CHK_ACL` does not return |
| `HIXL_CHK_HCCL_RET` / `HIXL_CHK_HCCL` | Report + ERROR (injects HCCL API name) + return or continue; the original HCCL error code is recorded in the log | HCCL API calls; `HIXL_CHK_HCCL_RET` returns the HIXL status converted by `ConvertHcommErrorToStatus`, `HIXL_CHK_HCCL` does not return |
| `HIXL_CHK_BOOL_RET_SPECIAL_STATUS(expr, status, ...)` | INFO + return, no error msg reported | Non-error early exits such as success and idempotent skip |
| `HIXL_CHK_BOOL_RET_WARN_STATUS(expr, status, ...)` | WARN + return, no error msg reported | Warning paths that are non-fatal and allow continuation after failure; requires review confirmation |
| `LLM_*` / `ADXL_*` series | Mapped to the same HIXL level and reporting behavior | `llm_datadist`, ADXL components; `*_NOLOG` only performs return checks without logging, and is subject to 3.1 and 6.1 |
| Python component unified logging interface | Maps DEBUG/INFO/WARNING/ERROR according to `ASCEND_GLOBAL_LOG_LEVEL` | Python bindings and upper layers; bare `print` must not be used for runtime logs |

## Judgment Criteria (False-Positive Prevention)

1. **General principle**: Report only issues that affect reading, searching, understanding, troubleshooting, or cause security risks; do not report synonym substitutions, more idiomatic wording, capitalization style, or sentence length; prefer omission to over-reporting.
2. **Review runtime output only**: Comments, documentation examples, code identifiers, and macro definitions themselves are not reported under logging rules; error message variables that can be confirmed to be output are checked as logs.
3. **Code identifiers first**: When a log references real functions, methods, macros, types, or protocol fields, keep the source spelling and do not correct against a natural-language dictionary; do not report spelling issues when uncertain.
4. **Judge level by full macro expansion**: When the outer name looks like INFO but ultimately resolves to an ERROR macro, judge as ERROR; WARNING saying `failed` and DEBUG mentioning `exception` are normal; field or action words such as `error_code`, `errno`, and `retry` are not misjudged by substring matching.
5. **Sensitive information**: Do not report when only words such as `password`, `token`, `key`, and `secret` appear without printing real values; report only when real values are actually printed; replace sensitive values in evidence with `[REDACTED]`.
6. **Custom printing**: `printf`, `cout`, etc. in C/C++ core business code are generally reported under this rule; Python, examples, and scripts are at the Low (advisory) level; unit test diagnostic output, project-custom log macros or wrapper function definitions and calls, and public CLI or pipeline protocol output are not reported; do not add this when a Chinese or spelling issue has already been reported.
7. **Units and magic numbers**: Counts, indices, dimensions, layer counts, thresholds, sizes, batches, channel counts, alignment bits, ports, format placeholders, and return code variables do not require units or meaning explanations; only elapsed time, memory, and bandwidth that may cause magnitude misunderstanding require units; report as magic numbers only hard-coded enumeration values whose meaning cannot be understood without looking up a table.
8. **Error descriptions, ranges, and configuration**: For general operation, system, or resource failures, stating the object or action is sufficient; do not force the current value, expected value, and error code; require paired information only when out-of-bounds, exceeding a limit, invalid range, or invalid configuration is explicitly expressed; placeholders or variable names do not count as actual values.
9. **Length and line breaks**: Report only when statically determined to exceed 1024 bytes or when a line break is explicitly written; do not report when dynamic variable length cannot be determined.
10. **Non-business ERROR, scenario levels, loops, and retries**: Do not report or be lenient when the source code cannot confirm business impact, log scenario semantics, whether the loop is normal, or whether rate limiting applies; allow retry implementations with a maximum count, rate limiting, aggregation, or a final failure log.
11. **ERROR and exception paths**: Allow when the same call chain has already output complete localization information; normal early returns, optional branches, and test assertions are not applicable; file information requirements are limited to file, directory, configuration, or model operations.
12. **Format arguments**: Do not report when the final format of a wrapper macro or argument types cannot be confirmed; for multi-line calls, read the complete arguments before judging; do not judge from a single grep line; check argument count, order, and type per 1.7 and Chapter 11 of `cpp-secure.md`, and report the same issue only once.

## Relationship with cpp-secure.md

- Chapter 11 of [cpp-secure.md](cpp-secure.md) is the authoritative rule for LOG API memory safety and format safety, covering null pointer arguments, argument count and order, argument types, released pointers, and the type mapping table; 1.7 of this specification defines the placeholder count, order, and type requirements in log review, with details and the type mapping following that chapter, and severities recorded in the four levels of this specification (`High` in `cpp-secure.md` corresponds to `High` in this specification).
- 12.1 of `cpp-secure.md` constrains hard-coded sensitive information in source code, and 4.1 of this specification constrains plaintext output in logs; the two are complementary.
- Do not report the same issue twice: log format argument count, order, and type issues are uniformly recorded under 1.7 of this specification, with the corresponding clause of Chapter 11 of `cpp-secure.md` referenced in the evidence; memory safety issues such as null pointers and released pointers are reported per `cpp-secure.md`; log content, level, units, localization information, sensitivity, and performance are reported per this specification.

## Checking and Scanning Requirements

### Automated Checks

- Before commit, `pre-commit`'s `log-spec-check` runs `python3 scripts/check_log_spec.py` on changed C/C++ files; it can also be run manually:

```bash
python3 scripts/check_log_spec.py <changed-files>
```

- The script can currently automatically check the argument count of registered macros, format conversion validity, total placeholder count, non-ASCII text or punctuation in format strings, `PRI*` macros, multi-line and string concatenation, and redundant arguments to `*_NOLOG`.
- The script does not check format argument types and order, the 1024-byte length and line breaks, empty CHECK messages, or all semantic rules; the above items must be scanned item by item manually or by AI.

### Development and Review Scanning Checklist

1. **Scan scope**: Scan only logs, error reports, and log helper functions in code newly added or modified this time; existing untouched lines are not retroactively checked. New or modified code must satisfy this specification.
2. **Exception and error paths**: Check item by item whether error returns, exceptions, failure statuses, and cleanup failure paths have logs; whether error descriptions, failed objects, key parameters, return codes or `errno`, valid ranges, or expected values are complete; whether the corresponding CHECK macros are used and errors are reported.
3. **Levels and value**: Check item by item whether the final expanded levels of INFO, WARNING, ERROR, and EVENT match the scenario, whether cross-level words appear, whether non-business errors abuse ERROR, and whether DEBUG/INFO have diagnostic value.
4. **Loops, retries, and data paths**: Check whether INFO and above logs exist in loops, whether retries repeatedly print underlying errors, and whether data paths print INFO/EVENT/DEBUG; whether a maximum count, rate limiting, aggregation, or a final failure log exists.
5. **Sensitive and personal information**: Check whether real keys, tokens, private keys, passwords, names, email addresses, or phone numbers are printed; whether redaction covers all branches; whether review evidence has been replaced with `[REDACTED]`.
6. **Message and format**: Chinese characters, full-width characters, spelling, grammar, unknown abbreviations, magic numbers, units, placeholder count/order/type, whether a single log entry is no more than 1024 bytes and has no line breaks; whether complete arguments have been read for multi-line calls.
7. **Macros and interfaces**: Check whether unified logging macros are bypassed (`printf`, `cout`, direct calls to `HIXL_RECORD`, etc.); whether `HIXL_EVENT` is abused as ordinary INFO; whether exceptions such as `SPECIAL_STATUS` and `WARN_STATUS` are reasonable.
8. **Security details**: Combined with `cpp-secure.md` 11.1–11.4, confirm null pointers, released pointers, and argument count, order, and type safety.

Code review reports should list the scan scope (diff files), automated check results, and rule-group conclusions in the "Logging and Documentation Specification Check" section; for issues found, record the severity, file line number, evidence, and fix suggestion by rule number.

## Mapping of Original Log Rule Numbers

The original Chapter 1 log rules 1.1–1.11 in `docs_specification.md` have been migrated and refined into this specification; historical review reports and PR records can be cross-referenced using the following mapping:

| Original No. | Original Rule | New No. |
|-------|-------|-------|
| 1.1 | Failures must print an error description and key information | 3.1, 3.2, 3.4 |
| 1.2 | Non-component interface failures must print API, error code, and parameters | 3.3 |
| 1.3 | External parameter validation and non-component interface failures must use HIXL CHECK macros | 6.1, 6.2 |
| 1.4 | All logs must use English | 1.1 |
| 1.5 | No grammar or spelling errors; avoid self-invented abbreviations | 1.2, 1.3 |
| 1.6 | Measurement information must include units | 1.5 |
| 1.7 | Sensitive information must not be logged in plaintext | 4.1 |
| 1.8 | Must not carry personal information | 4.2 |
| 1.9 | Performance-sensitive flows must not log run logs; production must not continuously output DEBUG | 5.3, 5.4 |
| 1.10 | Avoid repeatedly printing error logs in high-frequency loop bodies | 5.1, 5.2 |
| 1.11 | A single log entry must not exceed 1024 characters | 1.6 (counted in UTF-8 bytes and line breaks prohibited) |

The original Chapter 2 documentation specifications have been migrated and restructured into the [Documentation Specification](docs_specification.md) (adding clauses on document structure, Chinese-English synchronization, API/README consistency, and change linkage). Severities have been unified into the four levels Fatal, High, Medium, and Low; entries in the original "Medium" rules involving localization information, units, loops, and performance have been re-graded in this specification.

## References

- [CANN community general log review rules (cannbot-skills)](https://gitcode.com/cann/cannbot-skills/blob/master/infra/log-common-review/references/log-rules.md)
- [CANN log evaluation rules (openskills)](https://gitcode.com/cann-tools/openskills/blob/main/cann-log-evaluation/references/log-rules.md)
- [HIXL C++ Secure Coding Specifications](cpp-secure.md), Chapter 11, 12.1
- [HIXL Documentation Specification](docs_specification.md)
- [Pre-commit Guide](../precommit_guide.md)
