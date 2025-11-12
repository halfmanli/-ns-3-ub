// SPDX-License-Identifier: GPL-2.0-only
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
        .SetGroupName("UnifiedBus");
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
    m_random = SetAttribute("Min", DoubleValue(0.0));
    m_random = SetAttribute("Max", DoubleValue(1.0));
    m_pushWqeSegmentToTpCb = MakeCallback(&UbTransaction::OnScheduleWqeSegmentFinish, this);
}

void UbTransaction::TpInit(Ptr<UbTransportChannel> tp)
{
    m_tpnMap[tp->GetTpn()] = tp;
    m_tpRRIndex[tp->GetTpn()] = 0;
    m_tpSchedulingStatus[tp->GetTpn()] = false;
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
                                bool multiPath, std::ector<uint32_t> tpns)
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
    // 在事物层模式为ROL时只能开启单路径模式
    if (m_serviceMode == TransactionServiceMode::ROL) {
        NS_LOG_WARN("ROL, set to single path forced.");
        multiPath = false;
    }
    if (multiPath) {
        NS_LOG_DEBUG("Multiple tp");
        for (uint32_t i = 0; i< ubTransportGroup.size(); i++) {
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
            m_tpRelatedJetties[tpns[pos]].push_back(ubJetty)
        }
    }

    m_jettyTpGroup[jettyNum] = ubTransportGroup;

    NS_LOG_DEBUG("jetty bind tp:");
    for (auto it = m_jettyTpGroup.begin(); it != m_jettyTpGroup.end(); it++) {
        NS_LOG_DEBUG("jettyNum:" << it->first);
        for (uint32_t i = 0; i < it->second.size(); i++) {
            NS_LOG_DEBUG("tpn:" << it->second[i]->GetTpn());
        }
    }

    NS_LOG_DEBUG("tp related jetty:");
    for (auto it = m_jettyTpGroup.begin(); it != m_jettyTpGroup.end(); it++) {
        NS_LOG_DEBUG("tpn::" << it->first);
        for (uint32_t i = 0; i < it->second.size(); i++) {
            NS_LOG_DEBUG("jettyNum:" << it->second[i]->GetJettyNum());
        }
    }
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

    for (auto it = m_tpRelatedJetties.begin(); it != m_tpRelatedJetties.end(); it++){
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
    auto it = m_tpRelatedJetties.find(jettyNum);
    if (it != m_tpRelatedJetties.end()) {
        return it->second;
    }
    NS_LOG_DEBUG("UbJetty vector not found");
    return {};
}

void UbTransaction::TriggerScheduleWqeSegment(uint32_t jettyNum)
{
    // 遍历与该jetty绑定的tp， 全部进行调度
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
    } else {
        m_tpSchedulingStatus[tpn] = true;
    }
    // 
    auto m_tpRelatedJetties = GetTpRelatedJettyVec(tpn);
    //
    std::map<uint32_t, std::vector<Ptr<UbWqeSegment>>> remoteRequestSegMap;
    //
    if (m_tpRelatedJetties.find(tpn) != m_tpRelatedJetties[tpn].end()) {
        remoteRequestSegMap = m_tpRelatedRemoteRequests[tpn];
    }

    //
    uint32_t jettyCount = m_tpRelatedJetties.size();
    uint32_t rrCount = jettyCount + remoteRequestSegMap.size();

    if (rrCount == 0) {
        //
        m_tpSchedulingStatus[tpn] = false;
        return;
    }
    //
    if (tp->IsWqeSegmentLimited() || tp->GetWqeSegmentVecSize() > 1) {
        tp->SetTpFullStatus(true);
        NS_LOG_DEBUG("Full TP");
        //
        m_tpSchedulingStatus[tpn] = false;
        return;
    }

    //
    //
    if (m_tpRRIndex[tpn] > rrCount) {
        m_tpRRIndex[tpn] = 0;
    }

    uint32_t rrIndex = m_tpRRIndex[tpn] % rrCount;
    NS_LOG_DEBUG("This tp relatedJettys.size(): " << std::to_string(m_tpRelatedJetties.size()));
    NS_LOG_DEBUG("This tp RelatedRemoteRequests.size(): " << std::to_string(remoteRequestSegMap.size()));
    if (rrIndex < jettyCount) { //
        //
        Ptr<UbJetty> currentJetty = m_tpRelatedJetties[rrIndex];
        //
        if (currentJetty == nullptr) { //
            NS_LOG_WARN("Found null Jetty at index" << rrIndex);
            m_tpRRIndex[tpn] = (rrIndex + 1) % rrCount;
            ScheduleWqeSegment(tp);
        }
        // 
        Ptr<UbWqeSegment> wqeSegment = currentJetty->GetNextWqeSegment();
        if (wqeSegment != nullptr) {
            NS_LOG_INFO("Successfully got WQE Segment from Jetty: " << rrIndex);
            //
            wqeSegment->SetTpn(tpn);
            //
            m_tpRRIndex[tpn] = (rrIndex + 1) % rrCount;
            //
            Simulator::ScheduleNow(&UbTransaction::OnScheduleWqeSegmentFinish, this, wqeSegment);
        }
    } else { // 
        uint32_t remoteIndex = rrIndex - jettyCount;
        auto it = remoteRequestSegMap.begin();
        //
        std::advance(it, remoteIndex);
        std::vector<Ptr<UbWqeSegment>> segVec = it->second;
        //
        if (segVec.size() > 0) {
            Ptr<UbWqeSegment> wqeSegment = segVec[0];
            if (wqeSegment != nullptr) {
                NS_LOG_INFO("Successfully got WQE Segment from Jetty: " << remoteIndex);
                //
                m_tpRRIndex[tpn] = (rrIndex + 1) % rrCount;
                //
                Simulator::ScheduleNow(&UbTransaction::OnScheduleWqeSegmentFinish, this, wqeSegment);
            }
            it->second.erase(it->second.begin());
        }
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
    NS_LOG_INFO("WQE Segment Sends, taskId:" << segment->GetTaskId()
        << "TASSN: "<< segment->GetTaSsn());
    tp->WqeSegmentTriggerPortTransmit(segment);
    // TP调度状态重置
    m_tpSchedulingStatus[segment->GetTpn()] = false;
    ScheduleWqeSegment(tp);
}

bool UbTransaction::ProcessWqeSegmentComplete(Ptr<UbWqeSegment> wqeSegment)
{
    Ptr<UbJetty> jetty = GetJetty(wqeSegment->GetJettyNum());
    return jetty->ProcessWqeSegmentComplete(wqeSegment->GetTaSsn());
}

void UbTransaction::TriggerTpTransmit(uint32_t jettyNum)
{
    const std::vector<Ptr<UbTransportChannel>> ubTransportGroupVec = GetJettyRelatedTpVec(jettyNum);
    for (uint32_t i = 0; i < ubTransportGroupVec.size(); i++) {
        ubTransportGroupVec[i]->ApplyNextWqeSegment();
    }
}


// 用于判断某个wqe是否order
bool UbTransaction::IsOrderedByInitiator(Ptr<UbWqe> wqe)
{
    // ROI
    bool res;
    if (m_serviceMode == TransactionServiceMode::ROI) {
        // 判断NO/RO/SO关系
        switch (wqe->GetOrderType()) {
            case OrderType::ORDER_NO:
            case OrderType::ORDER_RELAX:
                res = true;
                break;
            case OrderType::ORDER_STRONG:
                res = (m_wqeVector[0] == wqe->GetWqeId());
                break;
            case OrderType::ORDER_RESERVED:
                res = true;
            default:
                res = true;
        }
    } else { // 不是ROI，直接返回true
        res = true;
    }
    return res;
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

void UbTransaction::AddWqe(Ptr<UbWqe> wqe)
{
    if (m_serviceMode == TransactionServiceMode::ROI
        && (wqe->GetOrderType() == OrderType::ORDER_RELAX || wqe->GetOrderType() == OrderType::ORDER_STRONG)) {
        m_wqeVector.push_back(wqe->GetWqeId());
    }
}

void UbTransaction::WqeFinish(Ptr<UbWqe> wqe)
{
    if (m_serviceMode == TransactionServiceMode::ROI) {
        // 从vector中寻找该wqe并删除
        auto it = std::find(m_wqeVector.begin(), m_wqeVector.end(), wqe->GetWqeId());
        if (it != m_wqeVector.end()) {
            m_wqeVector.erase(it);
        }
    }
}

void UbTransaction::DoDispose()
{
    NS_LOG_FUNCTION(this);
    m_wqeVector.clear();
    for (auto &it : m_jettyTpGroup) {
        for (auto tp : it.second) {
            tp = nullptr;
        }
    }
    m_jettyTpGroup.clear();
    m_random = nullptr;
    Object::DoDispose();
}

} // namespace ns3