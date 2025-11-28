// SPDX-License-Identifier: GPL-2.0-only
#include "ub-app.h"
#include "ns3/log.h"
#include "ns3/simulator.h"
#include "ns3/uinteger.h"
#include "ns3/callback.h"
#include "ns3/ub-datatype.h"
#include "ns3/ub-function.h"
#include "ub-traffic-gen.h"

namespace ns3 {

NS_LOG_COMPONENT_DEFINE("UbApp");

NS_OBJECT_ENSURE_REGISTERED(UbApp);
TypeId UbApp::GetTypeId(void)
{
    static TypeId tid =
        TypeId("ns3::UbApp")
            .SetParent<Application>()
            .SetGroupName("UnifiedBus")
            .AddConstructor<UbApp>()
            .AddAttribute("EnableMultiPath",
                          "Enable Multi Path",
                          BooleanValue(false),
                          MakeBooleanAccessor(&UbApp::m_multiPathEnable),
                          MakeBooleanChecker())
            .AddTraceSource("MemTaskStartsNotify",
                            "MEM Task Starts, taskId",
                            MakeTraceSourceAccessor(&UbApp::m_traceMemTaskStartsNotify),
                            "ns3::UbApp::MemTaskStartsNotify")
            .AddTraceSource("MemTaskCompletesNotify",
                            "MEM Task Completes, taskId",
                            MakeTraceSourceAccessor(&UbApp::m_traceMemTaskCompletesNotify),
                            "ns3::UbApp::MemTaskCompletesNotify")
            .AddTraceSource("WqeTaskStartsNotify",
                            "WQE Task Starts, taskId",
                            MakeTraceSourceAccessor(&UbApp::m_traceWqeTaskStartsNotify),
                            "ns3::UbApp::WqeTaskStartsNotify")
            .AddTraceSource("WqeTaskCompletesNotify",
                            "WQE Task Completes, taskId",
                            MakeTraceSourceAccessor(&UbApp::m_traceWqeTaskCompletesNotify),
                            "ns3::UbApp::WqeTaskCompletesNotify");
    return tid;
}

UbApp::UbApp()
{
}

UbApp::~UbApp()
{
}

void UbApp::GetTpnConn(TpConnectionManager tpConnection)
{
    m_tpnConn = tpConnection;
}

void UbApp::SetFinishCallback(Callback<void, uint32_t, uint32_t> cb, Ptr<UbJetty> jetty)
{
    jetty->SetClientCallback(cb);
}

void UbApp::SetFinishCallback(Callback<void, uint32_t> cb, Ptr<UbLdstInstance> ubLdstInstance)
{
    ubLdstInstance->SetClientCallback(cb);
}

void UbApp::DoDispose(void)
{
    Application::DoDispose();
}

void UbApp::SendTraffic(TrafficRecord record)
{
    if (record.priority == 0) {
        NS_LOG_DEBUG("Task uses the highest priority, not recommended.");
    }

    if (record.opType == "MEM_STORE" || record.opType == "MEM_LOAD") {
        // 内存语义发送
        UbMemOperationType type = UbMemOperationType::STORE;
        if (record.opType == "MEM_STORE") {
            type = UbMemOperationType::STORE;
        } else if (record.opType == "MEM_LOAD") {
            type = UbMemOperationType::LOAD;
        }
        auto ldstInstance = GetNode()->GetObject<UbLdstInstance>();
        Ptr<UbFunction> ubFunc = GetNode()->GetObject<UbController>()->GetUbFunction();
        SetFinishCallback(MakeCallback(&UbApp::OnMemTaskCompleted, this), ldstInstance);
        NS_LOG_INFO("MEM Task Starts, taskId: " << record.taskId);
        MemTaskStartsNotify(GetNode()->GetId(), record.taskId);
        std::vector<uint32_t> threadIds = {0, 1};
        ldstInstance->HandleLdstTask(record.sourceNode, record.destNode, record.dataSize,
                          record.taskId, type, threadIds, 0);
    } else if (record.opType == "URMA_WRITE"
               || record.opType == "URMA_WRITE_NOTIFY"
               || record.opType == "URMA_READ") {
        // URMA发送
        auto opcodeIt = TaOpcodeMap.find(record.opType);
        if (opcodeIt == TaOpcodeMap.end()) {
            NS_LOG_ERROR("Unsupported URMA opcode: " << record.opType);
            return;
        }
        TaOpcode opcode = opcodeIt->second;
        Ptr<UbFunction> ubFunc = GetNode()->GetObject<UbController>()->GetUbFunction();
        Ptr<UbTransaction> ubTa = GetNode()->GetObject<UbController>()->GetUbTransaction();
        bool jettyExist = ubFunc->IsJettyExists(m_jettyNum);
        if (jettyExist) {
            NS_LOG_ERROR("Jetty already exists");
            return;
        }
        ubFunc->CreateJetty(record.sourceNode, record.destNode, m_jettyNum);
        vector<uint32_t> m_tpns = m_tpnConn.GetTpns(
            m_getTpnRule, m_useShortestPath, record.sourceNode,
            record.destNode, UINT32_MAX, UINT32_MAX, record.priority);
        NS_ASSERT_MSG(m_tpns.empty() == false, "Tpns Not Exist");
        bool bindRst = ubTa->JettyBindTp(record.sourceNode, record.destNode,
                                        m_jettyNum, m_multiPathEnable, m_tpns);
        if (bindRst) {
            Ptr<UbJetty> curr_jetty = ubFunc->GetJetty(m_jettyNum);
            SetFinishCallback(MakeCallback(&UbApp::OnTaskCompleted, this), curr_jetty);
            NS_LOG_INFO("WQE Starts, jettyNum: " << m_jettyNum << " taskId: " << record.taskId);
            WqeTaskStartsNotify(GetNode()->GetId(), m_jettyNum, record.taskId);
            NS_LOG_INFO("[APPLICATION INFO] taskId: " << record.taskId << ",start time:" <<
                Simulator::Now().GetNanoSeconds() << "ns");
            Ptr<UbWqe> wqe = ubFunc->CreateWqe(record.sourceNode, record.destNode, record.dataSize,
                                               record.taskId, opcode);
            ubFunc->PushWqeToJetty(wqe, m_jettyNum);
        }
        m_jettyNum++; // m_jettyNum 在client里是唯一的，不重复的
    } else {
            NS_ASSERT_MSG(0, "TaOpcode Not Exist");
    }
}

void UbApp::OnTaskCompleted(uint32_t taskId, uint32_t jettyNum)
{
    NS_LOG_FUNCTION(this << taskId);
    if (m_internalResponseTasks.erase(taskId)) {
        NS_LOG_INFO("READ response completes send, taskId: " << taskId
                                                             << ",time:" << Simulator::Now().GetNanoSeconds() << "ns");
        return;
    }
    auto jettyIt = m_taskJettyMap.find(taskId);
    if (jettyIt == m_taskJettyMap.end()) {
        // 非本节点发起的任务
        return;
    }
    if (m_readAwaitingResponse.count(taskId)) {
        NS_LOG_INFO("READ request completes send, waiting response. taskId: " << taskId);
        return;
    }
    NS_LOG_INFO("WQE Completes, jettyNum: " << jettyNum << " taskId: " << taskId);
    WqeTaskCompletesNotify(GetNode()->GetId(), jettyNum, taskId);
    NS_LOG_INFO("[APPLICATION INFO] taskId: " << taskId << ",finish time:" << Simulator::Now().GetNanoSeconds() << "ns");
    m_taskJettyMap.erase(jettyIt);
    m_userTasks.erase(taskId);
    UbTrafficGen::Get()->OnTaskCompleted(taskId);
}

void UbApp::OnTestTaskCompleted(uint32_t taskId, uint32_t jettyNum)
{
    NS_LOG_FUNCTION(this << taskId);
    NS_LOG_INFO("WQE Completes, jettyNum:" << jettyNum << " taskId:" << taskId);
    WqeTaskCompletesNotify(GetNode()->GetId(), jettyNum, taskId);
    NS_LOG_INFO("[APPLICATION INFO] taskId:" << taskId << ",finish time:" << Simulator::Now().GetNanoSeconds() << "ns");
    Ptr<UbFunction> ubFunc = GetNode()->GetObject<UbController>()->GetUbFunction();
    UbTrafficGen::Get()->OnTaskCompleted(taskId);
}

void UbApp::OnMemTaskCompleted(uint32_t taskId)
{
    NS_LOG_FUNCTION(this << taskId);
    NS_LOG_INFO("MEM Task Completes, taskId: " << taskId);
    MemTaskCompletesNotify(GetNode()->GetId(), taskId);
    NS_LOG_INFO("[APPLICATION INFO] taskId: " << taskId << ",finish time:" << Simulator::Now().GetNanoSeconds() << "ns");
    UbTrafficGen::Get()->OnTaskCompleted(taskId);
}

void UbApp::MemTaskStartsNotify(uint32_t nodeId, uint32_t taskId)
{
    m_traceMemTaskStartsNotify(nodeId, taskId);
}

void UbApp::MemTaskCompletesNotify(uint32_t nodeId, uint32_t taskId)
{
    m_traceMemTaskCompletesNotify(nodeId, taskId);
}

void UbApp::WqeTaskStartsNotify(uint32_t nodeId, uint32_t jettyNum, uint32_t taskId)
{
    m_traceWqeTaskStartsNotify(nodeId, jettyNum, taskId);
}

void UbApp::WqeTaskCompletesNotify(uint32_t nodeId, uint32_t jettyNum, uint32_t taskId)
{
    m_traceWqeTaskCompletesNotify(nodeId, jettyNum, taskId);
}

bool UbApp::StartMessageTask(uint32_t sourceNode,
                             uint32_t destNode,
                             uint32_t dataSize,
                             uint32_t taskId,
                             uint8_t priority,
                             TaOpcode opcode,
                             bool internalTask,
                             bool hasForcedTaSsn,
                             uint32_t forcedTaSsn)
{
    Ptr<UbController> controller = GetNode()->GetObject<UbController>();
    Ptr<UbFunction> ubFunc = controller->GetUbFunction();
    Ptr<UbTransaction> ubTa = controller->GetUbTransaction();
    bool jettyExist = ubFunc->IsJettyExists(m_jettyNum);
    if (jettyExist) {
        NS_LOG_ERROR("Jetty already exists");
        return false;
    }
    ubFunc->CreateJetty(sourceNode, destNode, m_jettyNum);
    vector<uint32_t> tpns =
        m_tpnConn.GetTpns(m_getTpnRule, m_useShortestPath, sourceNode, destNode, UINT32_MAX, UINT32_MAX, priority);
    NS_ASSERT_MSG(tpns.empty() == false, "Tpns Not Exist");
    bool bindRst = ubTa->JettyBindTp(sourceNode, destNode, m_jettyNum, m_multiPathEnable, tpns);
    if (bindRst) {
        Ptr<UbJetty> currJetty = ubFunc->GetJetty(m_jettyNum);
        SetFinishCallback(MakeCallback(&UbApp::OnTaskCompleted, this), currJetty);
        if (!internalTask) {
            NS_LOG_INFO("WQE Starts, jettyNum: " << m_jettyNum << " taskId: " << taskId);
            WqeTaskStartsNotify(GetNode()->GetId(), m_jettyNum, taskId);
            NS_LOG_INFO("[APPLICATION INFO] taskId: " << taskId
                                                     << ",start time:" << Simulator::Now().GetNanoSeconds() << "ns");
            m_taskJettyMap[taskId] = m_jettyNum;
        }
        Ptr<UbWqe> wqe = ubFunc->CreateWqe(sourceNode, destNode, dataSize, taskId, opcode);
        if (hasForcedTaSsn) {
            wqe->SetForcedTaSsn(forcedTaSsn);
        }
        wqe->SetPriority(priority);
        ubFunc->PushWqeToJetty(wqe, m_jettyNum);
        if (!internalTask && opcode == TaOpcode::TA_OPCODE_READ) {
            ReadTaskState state;
            state.taSsnStart = wqe->GetTaSsnStart();
            state.totalSegments = wqe->GetTaSsnSize();
            state.receivedSegments.reserve(state.totalSegments);
            m_readTaskStates[taskId] = std::move(state);
        }
    }
    m_jettyNum++;
    return true;
}

void UbApp::HandleReadRequest(uint32_t requesterNodeId,
                              uint32_t taskId,
                              uint32_t dataSize,
                              uint8_t priority,
                              uint32_t requestTaSsn)
{
    NS_LOG_INFO("READ request received, requester: " << requesterNodeId << " taskId: " << taskId
                                                     << " dataSize: " << dataSize
                                                     << " priority: " << static_cast<uint32_t>(priority)
                                                     << " requestTaSsn: " << requestTaSsn);
    if (StartMessageTask(GetNode()->GetId(),
                         requesterNodeId,
                         dataSize,
                         taskId,
                         priority,
                         TaOpcode::TA_OPCODE_READ_RESPONSE,
                         true,
                         true,
                         requestTaSsn)) {
        NS_LOG_INFO("READ response enqueued, responder: " << GetNode()->GetId()
                                                          << " requester: " << requesterNodeId
                                                          << " taskId: " << taskId
                                                          << " forcedTaSsn: " << requestTaSsn);
        m_internalResponseTasks.insert(taskId);
    } else {
        NS_LOG_ERROR("READ response enqueue failed, requester: " << requesterNodeId << " taskId: " << taskId);
    }
}

void UbApp::HandleReadResponse(uint32_t taskId, uint32_t responseTaSsn)
{
    auto awaiting = m_readAwaitingResponse.find(taskId);
    if (awaiting == m_readAwaitingResponse.end()) {
        return;
    }
    auto stateIt = m_readTaskStates.find(taskId);
    NS_ASSERT_MSG(stateIt != m_readTaskStates.end(),
                  "READ response without recorded request state, taskId: " << taskId);
    ReadTaskState& state = stateIt->second;
    uint32_t start = state.taSsnStart;
    uint32_t end = start + state.totalSegments - 1;
    if (responseTaSsn < start || responseTaSsn > end) {
        NS_LOG_ERROR("READ response TASSN out of range, taskId: " << taskId << " start: " << start
                                                                  << " end: " << end
                                                                  << " actual: " << responseTaSsn);
        return;
    }
    auto insertResult = state.receivedSegments.insert(responseTaSsn);
    if (!insertResult.second) {
        NS_LOG_DEBUG("READ response duplicate segment, taskId: " << taskId << " taSsn: " << responseTaSsn);
        return;
    }
    if (state.receivedSegments.size() < state.totalSegments) {
        NS_LOG_INFO("READ response segment received, waiting remaining segments. taskId: "
                    << taskId << " progress: " << state.receivedSegments.size() << "/"
                    << state.totalSegments);
        return;
    }
    m_readTaskStates.erase(stateIt);
    auto jettyIt = m_taskJettyMap.find(taskId);
    if (jettyIt != m_taskJettyMap.end()) {
        WqeTaskCompletesNotify(GetNode()->GetId(), jettyIt->second, taskId);
        m_taskJettyMap.erase(jettyIt);
    }
    m_readAwaitingResponse.erase(awaiting);
    m_userTasks.erase(taskId);
    NS_LOG_INFO("[APPLICATION INFO] READ taskId: " << taskId
                                                   << ",finish time:" << Simulator::Now().GetNanoSeconds() << "ns");
    UbTrafficGen::Get()->OnTaskCompleted(taskId);
}

} // namespace ns3

