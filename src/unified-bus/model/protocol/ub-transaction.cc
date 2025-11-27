// SPDX-License-Identifier: GPL-2.0-only
#include "ns3/enum.h"
#include "ns3/log.h"
#include "ns3/simulator.h"

#include "ns3/ub-datatype.h"
#include "ns3/ub-controller.h"
#include "ns3/ub-transaction.h"

namespace ns3 {

NS_LOG_COMPONENT_DEFINE("UbTransaction");

NS_OBJECT_ENSURE_REGISTERED(UbTransaction);

TypeId UbTransaction::GetTypeId(void)
{
    static TypeId tid = TypeId("ns3::UbTransaction")
        .SetParent<Object>()
        .SetGroupName("UnifiedBus")
        .AddAttribute("DefaultServiceMode",
                      "Default Transaction Service Mode (ROI=0, ROT=1, ROL=2, UNO=3)",
                      EnumValue(TransactionServiceMode::ROI),
                      MakeEnumAccessor(&UbTransaction::m_defaultServiceMode),
                      MakeEnumChecker(TransactionServiceMode::ROI, "ROI",
                                      TransactionServiceMode::ROT, "ROT",
                                      TransactionServiceMode::ROL, "ROL",
                                      TransactionServiceMode::UNO, "UNO"));
    return tid;
}

UbTransaction::UbTransaction()
{
    NS_LOG_DEBUG("UbTransaction created");
}

UbTransaction::~UbTransaction()
{
}

UbTransaction::UbTransaction(Ptr<Node> node)
{
    m_nodeId = node->GetId();
    m_random = CreateObject<UniformRandomVariable>();
    m_random->SetAttribute("Min", DoubleValue(0.0));
    m_random->SetAttribute("Max", DoubleValue(1.0));
    m_pushWqeSegmentToTpCb = MakeCallback(&UbTransaction::OnScheduleWqeSegmentFinish, this);
}

void UbTransaction::TpInit(Ptr<UbTransportChannel> tp)
{
    m_tpnMap[tp->GetTpn()] = tp;
    m_tpRRIndex[tp->GetTpn()] = 0;
    m_tpSchedulingStatus[tp->GetTpn()] = false;
}

void UbTransaction::OnRemoteDataPacket(uint32_t tpn,
                                       uint32_t remoteNodeId,
                                       TaOpcode opcode,
                                       uint32_t iniTaSsn,
                                       uint32_t flowId,
                                       uint32_t flowSize,
                                       uint32_t payloadLen,
                                       uint8_t order,
                                       uint8_t iniRcType,
                                       uint32_t iniRcId)
{
    TransactionServiceMode mode = m_defaultServiceMode;
    // 如果是Target接收请求，iniRcId通常对应JettyNum
    // 如果是Initiator接收响应，iniRcId也对应JettyNum
    if (m_serviceMode.find(iniRcId) != m_serviceMode.end()) {
        mode = m_serviceMode[iniRcId];
    }

    if (mode == TransactionServiceMode::ROT) {
        PendingPacket packet;
        packet.tpn = tpn;
        packet.remoteNodeId = remoteNodeId;
        packet.opcode = opcode;
        packet.iniTaSsn = iniTaSsn;
        packet.flowId = flowId;
        packet.flowSize = flowSize;
        packet.payloadLen = payloadLen;
        packet.order = order;
        packet.iniRcType = iniRcType;
        packet.iniRcId = iniRcId;
        ProcessRotPacket(packet);
        return;
    }

    switch (opcode) {
        case TaOpcode::TA_OPCODE_READ:
            NS_LOG_INFO("Target received READ request tpn=" << tpn
                        << " fromNode=" << remoteNodeId
                        << " iniTaSsn=" << iniTaSsn
                        << " iniRcId=" << iniRcId
                        << " payloadLen=" << payloadLen);
            HandleIncomingReadRequest(tpn, remoteNodeId, iniTaSsn, flowId, payloadLen, order, iniRcType, iniRcId);
            break;
        case TaOpcode::TA_OPCODE_READ_RESPONSE:
            NS_LOG_INFO("Initiator received READ response tpn=" << tpn
                        << " fromNode=" << remoteNodeId
                        << " iniTaSsn=" << iniTaSsn
                        << " iniRcId=" << iniRcId
                        << " payloadLen=" << payloadLen);
            HandleIncomingReadResponse(iniRcId, iniTaSsn, payloadLen);
            break;
        default:
            break;
    }
}


Ptr<UbFunction> UbTransaction::GetFunction()
{
    return NodeList::GetNode(m_nodeId)->GetObject<UbController>()->GetUbFunction();
}

Ptr<UbJetty> UbTransaction::GetJetty(uint32_t jettyNum)
{
    return GetFunction()->GetJetty(jettyNum);

}

bool UbTransaction::JettyBindTp(uint32_t src, uint32_t dest, uint32_t jettyNum,
                                bool multiPath, std::vector<uint32_t> tpns)
{
    NS_LOG_DEBUG(this);
    Ptr<UbJetty> ubJetty = GetJetty(jettyNum);
    if (ubJetty == nullptr) {
        return false;
    }

    std::vector<Ptr<UbTransportChannel>> ubTransportGroup;

    for (uint32_t i = 0; i < tpns.size(); i++) {
        uint32_t tpn = tpns[i];
        ubTransportGroup.push_back(m_tpnMap[tpn]);
        if (m_tpRelatedJetties.find(tpn) == m_tpRelatedJetties.end()) {
            m_tpRelatedJetties[tpn] = std::vector<Ptr<UbJetty>>();
        }
    }
    // 在事务层模式为ROL时只能开启单路径模式
    if (m_serviceMode[jettyNum] == TransactionServiceMode::ROL) {
        NS_LOG_WARN("ROL, set to single path forced.");
        multiPath = false;
    }
    if (multiPath) {
        NS_LOG_DEBUG("Multiple tp");
        for (uint32_t i = 0; i < ubTransportGroup.size(); i++) {
            if (std::find(m_tpRelatedJetties[tpns[i]].begin(),
                          m_tpRelatedJetties[tpns[i]].end(),
                          ubJetty) == m_tpRelatedJetties[tpns[i]].end()) {
                m_tpRelatedJetties[tpns[i]].push_back(ubJetty);
            }
        }
    } else {
        NS_LOG_DEBUG("Single tp");
        double res = m_random->GetValue();
        int pos;
        if (res < 1.0) {
            pos = (int)(res * ubTransportGroup.size());
        } else {
            pos = ubTransportGroup.size() - 1;
        }
        if (std::find(m_tpRelatedJetties[tpns[pos]].begin(),
                      m_tpRelatedJetties[tpns[pos]].end(),
                      ubJetty) == m_tpRelatedJetties[tpns[pos]].end()) {
            m_tpRelatedJetties[tpns[pos]].push_back(ubJetty);
        }
    }

    m_jettyTpGroup[jettyNum] = ubTransportGroup;
    return true;
}

void UbTransaction::DestroyJettyTpMap(uint32_t jettyNum)
{
    auto itJettyTp = m_jettyTpGroup.find(jettyNum);
    if (itJettyTp != m_jettyTpGroup.end()) {
        // 解除关系
        m_jettyTpGroup.erase(itJettyTp);
        NS_LOG_DEBUG("Destroyed jetty in m_jettyTpGroup");
    } else {
        NS_LOG_WARN("Jetty Tp map not found for destruction");
    }

    for (auto it = m_tpRelatedJetties.begin(); it != m_tpRelatedJetties.end(); it++) {
        for (size_t i = 0; i < it->second.size(); i++) {
            if (it->second[i]->GetJettyNum() == jettyNum) {
                it->second.erase(it->second.begin() + i);
            }
        }
    }
}

const std::vector<Ptr<UbTransportChannel>> UbTransaction::GetJettyRelatedTpVec(uint32_t jettyNum)
{
    NS_LOG_DEBUG(this);
    auto it = m_jettyTpGroup.find(jettyNum);
    if (it != m_jettyTpGroup.end()) {
        return it->second;
    }
    NS_LOG_DEBUG("UbTransportChannel vector not found");
    return {};
}

std::vector<Ptr<UbJetty>> UbTransaction::GetTpRelatedJettyVec(uint32_t tpn)
{
    NS_LOG_DEBUG(this);
    auto it = m_tpRelatedJetties.find(tpn);
    if (it != m_tpRelatedJetties.end()) {
        return it->second;
    }
    NS_LOG_DEBUG("UbJetty vector not found");
    return {};
}

void UbTransaction::TriggerScheduleWqeSegment(uint32_t jettyNum)
{
    // 遍历与该jetty绑定的tp，全部进行调度
    auto tpVec = GetJettyRelatedTpVec(jettyNum);
    if (!tpVec.empty()) {
        for (uint32_t i = 0; i < tpVec.size(); i++) {
            Simulator::ScheduleNow(&UbTransaction::ScheduleWqeSegment, this, tpVec[i]);
        }
    }
}

void UbTransaction::ApplyScheduleWqeSegment(Ptr<UbTransportChannel> tp)
{
    Simulator::ScheduleNow(&UbTransaction::ScheduleWqeSegment, this, tp);
}

void UbTransaction::ScheduleWqeSegment(Ptr<UbTransportChannel> tp)
{
    uint32_t tpn = tp->GetTpn();

    // 若当前TP正处于调度状态，则结束，否则继续进行，并将状态设置为true
    if (m_tpSchedulingStatus[tpn]) {
        return;
    }
    m_tpSchedulingStatus[tpn] = true;
    // 找到tp相关的Jetty
    auto tpRelatedJetties = GetTpRelatedJettyVec(tpn);
    std::map<uint32_t, std::vector<Ptr<UbWqeSegment>>>* remoteRequestSegMap = nullptr;
    // 找到tp相关的remoteRequest
    auto remoteIt = m_tpRelatedRemoteRequests.find(tpn);
    if (remoteIt != m_tpRelatedRemoteRequests.end()) {
        remoteRequestSegMap = &remoteIt->second;
    }

    // 记录开始轮询的位置， 避免无限循环
    uint32_t jettyCount = tpRelatedJetties.size();
    uint32_t remoteCount = remoteRequestSegMap ? remoteRequestSegMap->size() : 0;
    uint32_t rrCount = jettyCount + remoteCount;

    // 该TP无对应jetty，不进行调度，状态重置
    if (rrCount == 0) {
        m_tpSchedulingStatus[tpn] = false;
        return;
    }

    // 当前TP队列满，不进行调度，状态重置
    if (tp->IsWqeSegmentLimited() ) {
        tp->SetTpFullStatus(true);
        NS_LOG_DEBUG("Full TP");
        // 满队列或满segment
        m_tpSchedulingStatus[tpn] = false;
        return;
    }

    // tp的wqesegment队列长度大于2，不进行调度，状态重置
    if (tp->GetWqeSegmentVecSize() > 1) {
        NS_LOG_DEBUG("tp wqe segment vector size > 1");
        m_tpSchedulingStatus[tpn] = false;
    }
    // m_tpRRIndex每次更新时都会进行取余操作，不会大于rrCount
    // 只有某个jetty完成后删除，导致rrCount变小时才会出现这种情况。此时重置轮询位置
    if (m_tpRRIndex[tpn] > rrCount) {
        m_tpRRIndex[tpn] = 0;
    }

    Ptr<UbWqeSegment> wqeSegment = nullptr;
    // 从tpRRIndex开始轮询，找到第一个非空且可以拿到wqesegment的jetty，获取wqesegment
    for (uint32_t i = 0; i < rrCount; i++) {
        uint32_t rrIndex = (m_tpRRIndex[tpn] + i) % rrCount;
        if (rrIndex < jettyCount) { // 轮询本地jetty
            // 获取当前jetty
            Ptr<UbJetty> currentJetty = tpRelatedJetties[rrIndex];
            if (currentJetty == nullptr) {
                continue;
            }
            wqeSegment = currentJetty->GetNextWqeSegment();
            if (wqeSegment == nullptr) {
                continue;
            }
        } else { // 轮询remoteRequest
            if (remoteRequestSegMap == nullptr) {
                continue;
            }
            uint32_t remoteSize = remoteRequestSegMap->size();
            if (remoteSize == 0) {
                continue;
            }
            uint32_t remoteIndex = (rrIndex - jettyCount) % remoteSize;
            auto it = remoteRequestSegMap->begin();
            std::advance(it, remoteIndex);
            while (it != remoteRequestSegMap->end() && it->second.empty()) {
                it = remoteRequestSegMap->erase(it);
            }
            if (it == remoteRequestSegMap->end()) {
                continue;
            }
            if (!it->second.empty()) {
                wqeSegment = it->second.front();
                it->second.erase(it->second.begin());
                if (it->second.empty()) {
                    remoteRequestSegMap->erase(it);
                }
            }
        }
        if (wqeSegment != nullptr) {
            m_tpRRIndex[tpn] = (rrIndex + 1) % rrCount;
            break;
        }
    }
    if (wqeSegment != nullptr) {
        wqeSegment->SetTpn(tpn);
        Simulator::ScheduleNow(&UbTransaction::OnScheduleWqeSegmentFinish, this, wqeSegment);
    } else {
        m_tpSchedulingStatus[tpn] = false;
    }

}

void UbTransaction::OnScheduleWqeSegmentFinish(Ptr<UbWqeSegment> segment)
{
    Ptr<UbTransportChannel> tp = m_tpnMap[segment->GetTpn()];
    segment->SetTpMsn(tp->GetMsnCnt());
    segment->SetPsnStart(tp->GetPsnCnt());
    tp->UpDatePsnCnt(segment->GetPsnSize());
    tp->UpDateMsnCnt(1);
    tp->PushWqeSegment(segment);
    NS_LOG_INFO((segment->IsRemoteSegment() ? "[READ_RESP]" : "[REQ]") << " WQE Segment Sends, taskId:"
        << segment->GetTaskId() << " TASSN:" << segment->GetTaSsn()
        << " opcode:" << static_cast<uint32_t>(segment->GetType()));
    tp->WqeSegmentTriggerPortTransmit(segment);
    // TP调度状态重置
    m_tpSchedulingStatus[segment->GetTpn()] = false;
    ScheduleWqeSegment(tp);
}

bool UbTransaction::ProcessWqeSegmentComplete(Ptr<UbWqeSegment> wqeSegment)
{
    if (wqeSegment == nullptr) {
        return false;
    }
    if (wqeSegment->IsRemoteSegment()) {
        return true;
    }
    Ptr<UbJetty> jetty = GetJetty(wqeSegment->GetJettyNum());
    if (!jetty) {
        return false;
    }
    return jetty->ProcessWqeSegmentComplete(wqeSegment->GetTaSsn());
}

void UbTransaction::TriggerTpTransmit(uint32_t jettyNum)
{
    const std::vector<Ptr<UbTransportChannel>> ubTransportGroupVec = GetJettyRelatedTpVec(jettyNum);
    for (uint32_t i = 0; i < ubTransportGroupVec.size(); i++) {
        ubTransportGroupVec[i]->ApplyNextWqeSegment();
    }
}

bool UbTransaction::IsOrderedByInitiator(uint32_t jettyNum, Ptr<UbWqe> wqe)
{
    if (m_serviceMode.find(jettyNum) == m_serviceMode.end()) {
        // 若未单独设置，使用默认模式检查
        if (m_defaultServiceMode != TransactionServiceMode::ROI) {
            return true;
        }
    } else {
        if (m_serviceMode[jettyNum] != TransactionServiceMode::ROI) { // 不是ROI，直接返回true
            return true;
        }
    }
    bool res = false;
    bool orderedEmpty = m_jettyOrderedWqe[jettyNum].empty();
    switch (wqe->GetOrderType()) {
        case OrderType::ORDER_NO:
        case OrderType::ORDER_RESERVED:
            res = true;
            break;
        case OrderType::ORDER_RELAX:
            NS_ASSERT_MSG(!orderedEmpty, "RO/SO Wqe should in Ordered vector!");
            res = true;
            break;
        case OrderType::ORDER_STRONG:
            NS_ASSERT_MSG(!orderedEmpty, "RO/SO Wqe should in Ordered vector!");
            res = (m_jettyOrderedWqe[jettyNum].front() == wqe->GetWqeId());
            break;
        default:
            NS_ASSERT_MSG(0, "Invalid Transaction Order Type!");
    }
    return res;
}

void UbTransaction::SetTransactionServiceMode(uint32_t jettyNum, TransactionServiceMode mode)
{
    m_serviceMode[jettyNum] = mode;
    // ROI模式下且wqeVector中尚无该jetty的记录，则新建
    if (mode == TransactionServiceMode::ROI && m_jettyOrderedWqe.find(jettyNum) == m_jettyOrderedWqe.end()) {
        m_jettyOrderedWqe[jettyNum] = std::vector<uint32_t>();
    }
    if (mode == TransactionServiceMode::ROT && m_rotRecvStates.find(jettyNum) == m_rotRecvStates.end()) {
        m_rotRecvStates[jettyNum] = RotState();
        // 默认期望的初始SSN为0，如果协议规定握手时同步，这里需要调整
        m_rotRecvStates[jettyNum].nextExpectedSsn = 0; 
        NS_LOG_INFO("Initialize ROT state for jetty " << jettyNum);
    }
}

TransactionServiceMode UbTransaction::GetTransactionServiceMode(uint32_t jettyNum)
{
    if (m_serviceMode.find(jettyNum) != m_serviceMode.end()) {
        return m_serviceMode[jettyNum];
    } else { //返回默认
        return m_defaultServiceMode;
    }
}


bool UbTransaction::IsOrderedByTarget(Ptr<UbWqe> wqe)
{
    NS_LOG_DEBUG("IsOrderedByTarget");
    return true;
}

bool UbTransaction::IsReliable(Ptr<UbWqe> wqe)
{
    return true;
}

bool UbTransaction::IsUnreliable(Ptr<UbWqe> wqe)
{
    return false;
}

void UbTransaction::AddWqe(uint32_t jettyNum, Ptr<UbWqe> wqe)
{
    TransactionServiceMode mode = m_defaultServiceMode;
    if (m_serviceMode.find(jettyNum) != m_serviceMode.end()) {
        mode = m_serviceMode[jettyNum];
    } else {
        // 初始化默认状态
        SetTransactionServiceMode(jettyNum, mode);
    }

    // ROI模式且wqe是RO或SO
    if (mode == TransactionServiceMode::ROI
        && (wqe->GetOrderType() == OrderType::ORDER_RELAX || wqe->GetOrderType() == OrderType::ORDER_STRONG)) {
        m_jettyOrderedWqe[jettyNum].push_back(wqe->GetWqeId());
    }

    if (wqe && wqe->GetType() == TaOpcode::TA_OPCODE_READ) {
        NS_LOG_INFO("Initiator enqueue READ WQE jetty=" << jettyNum
                    << " wqeId=" << wqe->GetWqeId()
                    << " size=" << wqe->GetSize());
        RegisterReadWqe(jettyNum, wqe);
    }
}

void UbTransaction::WqeFinish(uint32_t jettyNum, Ptr<UbWqe> wqe)
{
    if (m_serviceMode.find(jettyNum) == m_serviceMode.end() || m_serviceMode[jettyNum] != TransactionServiceMode::ROI) {
        return;
    }
    // 从vector中寻找该wqe并删除
    auto it = std::find(m_jettyOrderedWqe[jettyNum].begin(), m_jettyOrderedWqe[jettyNum].end(), wqe->GetWqeId());
    if (it != m_jettyOrderedWqe[jettyNum].end()) {
        m_jettyOrderedWqe[jettyNum].erase(it);
    }
    if (wqe && wqe->GetType() == TaOpcode::TA_OPCODE_READ) {
        m_readWqeStates.erase(wqe->GetWqeId());
    }
}

void UbTransaction::RegisterReadWqe(uint32_t jettyNum, Ptr<UbWqe> wqe)
{
    if (!wqe) {
        return;
    }
    ReadWqeState state;
    state.wqe = wqe;
    state.jettyNum = jettyNum;
    state.segmentsTotal = wqe->GetTaSsnSize();
    state.segmentsCompleted = 0;
    state.bytesExpected = wqe->GetSize();
    state.bytesReceived = 0;
    m_readWqeStates[wqe->GetWqeId()] = state;
    NS_LOG_INFO("Initiator register READ state jetty=" << jettyNum << " wqeId=" << wqe->GetWqeId()
                << " segments=" << state.segmentsTotal
                << " bytes=" << state.bytesExpected);

    uint64_t remaining = wqe->GetSize();
    uint32_t baseSsn = wqe->GetTaSsnStart();
    for (uint32_t idx = 0; idx < wqe->GetTaSsnSize(); ++idx) {
        uint32_t ssn = baseSsn + idx;
        uint32_t chunk = static_cast<uint32_t>(std::min<uint64_t>(remaining, UB_WQE_TA_SEGMENT_BYTE));
        uint64_t key = ComposeReadKey(jettyNum, ssn);
        m_readSsnToWqe[key] = wqe->GetWqeId();
        if (remaining > chunk) {
            remaining -= chunk;
        } else {
            remaining = 0;
        }
    }
}

void UbTransaction::HandleIncomingReadRequest(uint32_t tpn,
                                              uint32_t remoteNodeId,
                                              uint32_t iniTaSsn,
                                              uint32_t flowId,
                                              uint32_t payloadLen,
                                              uint8_t order,
                                              uint8_t iniRcType,
                                              uint32_t iniRcId)
{
    (void)remoteNodeId;
    auto tpIt = m_tpnMap.find(tpn);
    if (tpIt == m_tpnMap.end() || payloadLen == 0) {
        return;
    }
    NS_LOG_INFO("Target assembling READ response tpn=" << tpn
                << " iniRcId=" << iniRcId
                << " iniTaSsn=" << iniTaSsn
                << " payloadLen=" << payloadLen
                << " order=" << static_cast<uint32_t>(order));
    Ptr<UbTransportChannel> tp = tpIt->second;
    Ptr<UbWqeSegment> segment = CreateObject<UbWqeSegment>();
    segment->SetSrc(tp->GetSrc());
    segment->SetDest(tp->GetDest());
    segment->SetSport(tp->GetSport());
    segment->SetDport(tp->GetDport());
    segment->SetType(TaOpcode::TA_OPCODE_READ_RESPONSE);
    segment->SetSize(payloadLen);
    segment->SetPriority(static_cast<UbPriority>(tp->GetPriority()));
    segment->SetTaskId(flowId);
    segment->SetWqeSize(payloadLen);
    segment->SetOrderType(static_cast<OrderType>(order));
    segment->SetSip(tp->GetSip());
    segment->SetDip(tp->GetDip());
    segment->SetJettyNum(iniRcId);
    segment->SetTaMsn(0);
    segment->SetTaSsn(static_cast<uint16_t>(iniTaSsn));
    segment->SetIniRcType(iniRcType);
    segment->SetIniRcId(iniRcId);
    segment->SetTvEnabled(false);
    segment->SetRemoteSegment(true);
    segment->SetTpn(tpn);

    m_tpRelatedRemoteRequests[tpn][iniRcId].push_back(segment);
    tp->ApplyNextWqeSegment();
}

void UbTransaction::HandleIncomingReadResponse(uint32_t iniRcId,
                                               uint32_t iniTaSsn,
                                               uint32_t payloadLen)
{
    NS_LOG_INFO("Initiator merging READ response iniRcId=" << iniRcId
                << " iniTaSsn=" << iniTaSsn
                << " payloadLen=" << payloadLen);
    uint64_t key = ComposeReadKey(iniRcId, iniTaSsn);
    auto wqeIt = m_readSsnToWqe.find(key);
    if (wqeIt == m_readSsnToWqe.end()) {
        return;
    }
    uint32_t wqeId = wqeIt->second;
    auto stateIt = m_readWqeStates.find(wqeId);
    if (stateIt == m_readWqeStates.end()) {
    m_readSsnToWqe.erase(wqeIt);
        return;
    }
    auto& state = stateIt->second;
    state.bytesReceived += payloadLen;
    state.segmentsCompleted++;
    m_readSsnToWqe.erase(wqeIt);
    if ((state.segmentsCompleted >= state.segmentsTotal)
        || (state.bytesReceived >= state.bytesExpected)) {
        Ptr<UbWqe> wqe = state.wqe;
        uint32_t jettyNum = state.jettyNum;
        m_readWqeStates.erase(stateIt);
        if (wqe) {
            wqe->MarkResponseDone();
        }
        auto jetty = GetJetty(jettyNum);
        if (jetty) {
            jetty->OnReadResponseCompleted(wqeId);
        }
    }
}

void UbTransaction::ProcessRotPacket(const PendingPacket& packet)
{
    uint32_t jettyNum = packet.iniRcId;
    auto it = m_rotRecvStates.find(jettyNum);
    if (it == m_rotRecvStates.end()) {
        NS_LOG_WARN("ROT state not found for jetty " << jettyNum << ", fallback to direct deliver");
        DeliverPacket(packet);
        return;
    }

    RotState& state = it->second;
    uint32_t ssn = packet.iniTaSsn;

    NS_LOG_INFO("ROT Process: jetty=" << jettyNum << " ssn=" << ssn << " expected=" << state.nextExpectedSsn);

    if (ssn == state.nextExpectedSsn) {
        // 顺序到达
        DeliverPacket(packet);
        state.nextExpectedSsn++;

        // 检查缓存中是否有后续包
        while (!state.buffer.empty()) {
            auto bufIt = state.buffer.begin();
            if (bufIt->first == state.nextExpectedSsn) {
                NS_LOG_INFO("ROT Deliver Buffered: jetty=" << jettyNum << " ssn=" << bufIt->first);
                DeliverPacket(bufIt->second);
                state.nextExpectedSsn++;
                state.buffer.erase(bufIt);
            } else {
                break;
            }
        }
    } else if (ssn > state.nextExpectedSsn) {
        // 乱序到达（超前），缓存
        NS_LOG_INFO("ROT Buffer: jetty=" << jettyNum << " ssn=" << ssn << " expected=" << state.nextExpectedSsn);
        // TODO: 增加缓存大小限制检查
        state.buffer[ssn] = packet;
    } else {
        // 过期包（重复包），丢弃
        NS_LOG_WARN("ROT Drop Duplicate/Expired: jetty=" << jettyNum << " ssn=" << ssn << " expected=" << state.nextExpectedSsn);
    }
}

void UbTransaction::DeliverPacket(const PendingPacket& packet)
{
    switch (packet.opcode) {
        case TaOpcode::TA_OPCODE_READ:
            NS_LOG_INFO("Target received READ request tpn=" << packet.tpn
                        << " fromNode=" << packet.remoteNodeId
                        << " iniTaSsn=" << packet.iniTaSsn
                        << " iniRcId=" << packet.iniRcId
                        << " payloadLen=" << packet.payloadLen);
            HandleIncomingReadRequest(packet.tpn, packet.remoteNodeId, packet.iniTaSsn, packet.flowId, packet.payloadLen, packet.order, packet.iniRcType, packet.iniRcId);
            break;
        case TaOpcode::TA_OPCODE_READ_RESPONSE:
            NS_LOG_INFO("Initiator received READ response tpn=" << packet.tpn
                        << " fromNode=" << packet.remoteNodeId
                        << " iniTaSsn=" << packet.iniTaSsn
                        << " iniRcId=" << packet.iniRcId
                        << " payloadLen=" << packet.payloadLen);
            HandleIncomingReadResponse(packet.iniRcId, packet.iniTaSsn, packet.payloadLen);
            break;
        case TaOpcode::TA_OPCODE_WRITE_NOTIFY:
            NS_LOG_INFO("Target received WRITE_NOTIFY tpn=" << packet.tpn
                        << " fromNode=" << packet.remoteNodeId
                        << " iniTaSsn=" << packet.iniTaSsn
                        << " iniRcId=" << packet.iniRcId);
            // Notify logic can be added here if needed in TA layer.
            // Currently it's mainly handled in TP layer logging or upper layer callbacks?
            // For now, just consuming the SSN is the key for ROT.
            break;
        case TaOpcode::TA_OPCODE_WRITE:
            NS_LOG_INFO("Target received WRITE tpn=" << packet.tpn
                        << " fromNode=" << packet.remoteNodeId
                        << " iniTaSsn=" << packet.iniTaSsn
                        << " iniRcId=" << packet.iniRcId);
            // WRITE usually doesn't trigger TA level events, but ROT needs to order it.
            break;
        default:
            NS_LOG_WARN("Unsupported Opcode in ROT DeliverPacket: " << static_cast<int>(packet.opcode));
            break;
    }
}

void UbTransaction::DoDispose()
{
    NS_LOG_FUNCTION(this);
    m_tpnMap.clear();
    m_jettyOrderedWqe.clear();
    for (auto &it : m_jettyTpGroup) {
        for (auto tp : it.second) {
            tp = nullptr;
        }
    }
    m_jettyTpGroup.clear();
    for (auto &it : m_tpRelatedJetties) {
        for(auto jetty : it.second) {
            jetty = nullptr;
        }
    }
    m_tpRelatedJetties.clear();
    for (auto &it : m_tpRelatedRemoteRequests) {
        for (auto &remoteMap : it.second) {
            for (auto segment : remoteMap.second) {
                segment = nullptr;
            }
        }
    }
    m_tpRelatedRemoteRequests.clear();
    m_tpRRIndex.clear();
    m_tpSchedulingStatus.clear();
    m_random = nullptr;
    m_serviceMode.clear();
    for (auto &it : m_jettyOrderedWqe) {
        it.second.clear();
    }
    m_jettyOrderedWqe.clear(); 
    Object::DoDispose();
}

} // namespace ns3