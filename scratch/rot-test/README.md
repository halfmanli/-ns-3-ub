# ROT/ROI/ROL Transaction Mode Verification

本测试用例 (`scratch/rot-test`) 用于验证 Unified Bus (UB) 仿真平台中不同事务服务模式（Transaction Service Modes）的正确性，特别是 **ROT (Reliable Ordered by Target)** 模式下的乱序重排机制。

## 1. 事务服务模式简介

UB 支持多种事务服务模式，用户可以根据业务对时延、带宽和一致性的需求进行选择：

*   **ROI (Reliable Ordered by Initiator)**:
    *   **机制**: 发起端（Initiator）负责保序。如果前一个 WQE 未完成，后续有顺序要求的 WQE 不会发送。
    *   **特点**: 逻辑简单，接收端无需重排缓存，但并发度受限（Head-of-Line Blocking）。
*   **ROT (Reliable Ordered by Target)**:
    *   **机制**: 发起端可以并发乱序发送。接收端（Target）维护重排缓存（Reorder Buffer），确保按 SSN (Segment Sequence Number) 顺序执行/递交。
    *   **特点**: 高并发，带宽利用率高（支持多路径乱序传输），但接收端需要消耗内存资源。
*   **ROL (Reliable Ordered by Lower Layer)**:
    *   **机制**: 依赖下层（Transport/Network）保证顺序。通常强制绑定到单路径（Single TP）。
    *   **特点**: 事务层零开销，依赖底层能力。
*   **UNO (Unreliable No Order)**:
    *   **机制**: 不保证可靠性和顺序。

## 2. 如何配置模式

本平台采用 **“全局默认 + 逐流覆盖”** 的配置策略。

### 方法 A：流级配置 (推荐用于异构流量)
在 `traffic.csv` 文件的最后一列指定模式。这会覆盖全局默认设置。

**格式**:
```csv
taskId, src, dst, size, opType, priority, delay, phaseId, depend, serviceMode
```

**示例** (`scratch/rot-test/traffic.csv`):
```csv
# 强制该流使用 ROT 模式
2,1,0,2000000,URMA_WRITE_NOTIFY,7,15ns,1,0,ROT
# 强制该流使用 ROI 模式
3,1,0,1000,URMA_WRITE,7,20ns,2,1,ROI
```

### 方法 B：全局配置 (推荐用于基准测试)
在 `network_attribute.txt` 中设置 `UbTransaction` 的默认属性。

**示例** (`scratch/rot-test/network_attribute.txt`):
```text
# 可选值: ROI, ROT, ROL, UNO
default ns3::UbTransaction::DefaultServiceMode "ROT"
```
*注意：如果在 `traffic.csv` 中留空，则应用此默认值。*

## 3. 验证方法

### 3.1 运行测试
确保开启了 `UbTransaction` 的日志组件，以便观察内部状态。

```bash
NS_LOG="UbTransaction=info" ./ns3 run "scratch/ub-quick-example scratch/rot-test"
```

### 3.2 预期日志分析

#### ROT 模式下
如果是 **ROT** 模式，且网络层开启了多路径（`UsePacketSpray "true"`），你应该能看到以下关键行为：

1.  **状态初始化**:
    ```text
    Initialize ROT state for jetty 1
    ```
2.  **乱序缓存 (Buffering)**:
    当后续的包（SSN较大）先于前序包到达时：
    ```text
    ROT Process: jetty=1 ssn=5 expected=4
    ROT Buffer: jetty=1 ssn=5 expected=4
    ```
3.  **重排递交 (Reordering)**:
    当缺失的包终于到达时，缓存中的包会被连续触发：
    ```text
    ROT Process: jetty=1 ssn=4 expected=4
    ROT Deliver Buffered: jetty=1 ssn=5
    ```

#### ROI 模式下
如果是 **ROI** 模式，发起端会等待 ACK 回来后才发送下一条有顺序依赖的 WQE，因此你在 Target 端通常只会看到顺序到达的请求，不会触发 `ROT Buffer` 逻辑。

## 4. 目录结构
*   `traffic.csv`: 定义了 3 条流，均显式指定为 ROT 模式。
*   `network_attribute.txt`: 开启了 `EnableMultiPath` 和 `UsePacketSpray` 以人为制造网络层的乱序，从而测试 ROT 的重排能力。
*   `topology.csv`: 简单的两节点直连或交换机拓扑。

