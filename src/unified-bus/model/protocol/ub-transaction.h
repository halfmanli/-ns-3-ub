// SPDX-License-Identifier: GPL-2.0-only
#ifndef UB_TRANSACTION_H
#define UB_TRANSACTION_H

#include <ns3/node.h>
#include <vector>
#include <unordered_map>
#include "ns3/ub-datatype.h"
#include "ns3/ub-network-address.h"
#include "ns3/random-variable-stream.h"
#include "ns3/callback.h"

namespace ns3 {
    /**
     * @brief Transaction Service Mode enumeration
     */
    enum class TransactionServiceMode : uint8_t {
        ROI = 0,    // Reliable Ordered by Initiator
        ROT = 1,    // Reliable Ordered by Target
        ROL = 2,    // Reliable Ordered by Lower Layer
        UNO = 3     // Unreliable No Order
    };

    class UbController;
    class UbJetty;
    class UbFunction;
    class UbTransportChannel;
    /**
    * @brief
    */
    class UbTransaction : public Object {
    public:

        static TypeId GetTypeId(void);

        UbTransaction();
        UbTransaction(Ptr<Node> node);
        virtual ~UbTransaction();

        Ptr<UbFunction> GetFunction();

        Ptr<UbJetty> GetJetty(uint32_t jettyNum);

        bool JettyBindTp(uint32_t src, uint32_t dest, uint32_t jettyNum, bool multiPath, std::vector<uint32_t> tpns);

        void DestroyJettyTpMap(uint32_t jettyNum);

        const std::vector<Ptr<UbTransportChannel>> GetJettyRelatedTpVec(uint32_t jettyNum);

        std::vector<Ptr<UbJetty>> GetTpRelatedJettyVec(uint32_t tpn);

        // function层调用
        void TriggerScheduleWqeSegment(uint32_t jettyNum);

        // tp调用
        void ApplyScheduleWqeSegment(Ptr<UbTransportChannel> tp);

        bool ProcessWqeSegmentComplete(Ptr<UbWqeSegment> wqeSegment);

        void TriggerTpTransmit(uint32_t jettyNum);

        void TpInit(Ptr<UbTransportChannel> tp);

        void OnRemoteDataPacket(uint32_t tpn,
                                uint32_t remoteNodeId,
                                TaOpcode opcode,
                                uint32_t iniTaSsn,
                                uint32_t flowId,
                                uint32_t flowSize,
                                uint32_t payloadLen,
                                uint8_t order,
                                uint8_t iniRcType,
                                uint32_t iniRcId);

        // 判断wqe是否能发送
        bool IsOrderedByInitiator(uint32_t jettyNum, Ptr<UbWqe> wqe);
        // TODO: support ROT
        bool IsOrderedByTarget(Ptr<UbWqe> wqe);
        // TODO: support Reliable
        bool IsReliable(Ptr<UbWqe> wqe);
        bool IsUnreliable(Ptr<UbWqe> wqe);

        void SetTransactionServiceMode(uint32_t jettyNum, TransactionServiceMode mode);
        TransactionServiceMode GetTransactionServiceMode(uint32_t jettyNum);

        // 新增wqe任务
        void AddWqe(uint32_t jettyNum, Ptr<UbWqe> wqe);

        // 某个wqe完成，刷新状态
        void WqeFinish(uint32_t jettyNum, Ptr<UbWqe> wqe);

    private:

        void DoDispose() override;

        void ScheduleWqeSegment(Ptr<UbTransportChannel> tp);

        void OnScheduleWqeSegmentFinish(Ptr<UbWqeSegment> segment);

        uint32_t m_nodeId;

        // Tpn和Tp的对应map
        std::map<uint32_t, Ptr<UbTransportChannel>> m_tpnMap;
        // Jetty和TP的绑定关系
        std::map<uint32_t, std::vector<Ptr<UbTransportChannel>>> m_jettyTpGroup;
        // Tp与jetty的绑定关系
        std::map<uint32_t, std::vector<Ptr<UbJetty>>> m_tpRelatedJetties;
        //  TP收到的各个remote解析后存储的segment
        // tp1: remoteJetty1: [seg1, seg2, ...]
        //      remoteJetty2: [seg3, seg4, ...]
        // tp2: remoteJetty3: [seg5, seg6, ...]
        //      remoteJetty4: [seg7, seg8, ...]
        std::map<uint32_t, std::map<uint32_t, std::vector<Ptr<UbWqeSegment>>>> m_tpRelatedRemoteRequests;

        // 记录每个TP下次轮询的开始位置
        std::map<uint32_t, uint32_t> m_tpRRIndex;
        // 记录每个TP当前是否正处于调度WqeSegment的过程中
        std::map<uint32_t, bool> m_tpSchedulingStatus;
        Ptr<UniformRandomVariable> m_random;        //随机数产生工具，伪随机，多次仿真可复现

        Callback<void, Ptr<UbWqeSegment>> m_pushWqeSegmentToTpCb;
        // 记录每个jetty对应的serviceMode
        std::map<uint32_t, TransactionServiceMode> m_serviceMode;
        TransactionServiceMode m_defaultServiceMode = TransactionServiceMode::ROI; // 默认服务模式

        // 每个jetty存储wqe的id顺序
        std::map<uint32_t, std::vector<uint32_t>> m_jettyOrderedWqe;
        
        // ROT Support
        struct PendingPacket {
            uint32_t tpn;
            uint32_t remoteNodeId;
            TaOpcode opcode;
            uint32_t iniTaSsn;
            uint32_t flowId;
            uint32_t flowSize;
            uint32_t payloadLen;
            uint8_t order;
            uint8_t iniRcType;
            uint32_t iniRcId;
        };

        struct RotState {
             uint32_t nextExpectedSsn = 0;
             std::map<uint32_t, PendingPacket> buffer;
        };
        std::unordered_map<uint32_t, RotState> m_rotRecvStates;

        void ProcessRotPacket(const PendingPacket& packet);
        void DeliverPacket(const PendingPacket& packet);

        struct ReadWqeState {
            Ptr<UbWqe> wqe;
            uint32_t jettyNum;
            uint32_t segmentsTotal;
            uint32_t segmentsCompleted;
            uint64_t bytesExpected;
            uint64_t bytesReceived;
        };
        std::unordered_map<uint32_t, ReadWqeState> m_readWqeStates;
        std::unordered_map<uint64_t, uint32_t> m_readSsnToWqe;

        uint64_t ComposeReadKey(uint32_t jettyNum, uint32_t ssn) const
        {
            return (static_cast<uint64_t>(jettyNum) << 32) | static_cast<uint64_t>(ssn);
        }

        void RegisterReadWqe(uint32_t jettyNum, Ptr<UbWqe> wqe);
        void HandleIncomingReadRequest(uint32_t tpn,
                                       uint32_t remoteNodeId,
                                       uint32_t iniTaSsn,
                                       uint32_t flowId,
                                       uint32_t payloadLen,
                                       uint8_t order,
                                       uint8_t iniRcType,
                                       uint32_t iniRcId);
        void HandleIncomingReadResponse(uint32_t iniRcId,
                                        uint32_t iniTaSsn,
                                        uint32_t payloadLen);
    };

} // namespace ns3

#endif /* UB_TRANSACTION_H */
