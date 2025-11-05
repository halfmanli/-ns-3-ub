// SPDX-License-Identifier: GPL-2.0-only
/**
 * @file ub-test.cc
 * @brief Test suite for the unified-bus module
 * 
 * This file contains unit tests for the unified-bus functionality,
 * including basic object creation, configuration, and core features.
 */

#include "ns3/test.h"
#include "ns3/ub-app.h"
#include "ns3/ub-traffic-gen.h"
#include "ns3/ub-controller.h"
#include "ns3/ub-function.h"
#include "ns3/ub-transaction.h"
#include "ns3/ub-datatype.h"
#include "ns3/ub-transport.h"
#include "ns3/ub-congestion-control.h"
#include "ns3/ub-header.h"
#include "ns3/log.h"
#include "ns3/simulator.h"
#include "ns3/config.h"
#include "ns3/rng-seed-manager.h"
#include "ns3/node-container.h"

using namespace ns3;
using namespace utils;

NS_LOG_COMPONENT_DEFINE("UbTest");

/**
 * @brief Unified-bus functionality test
 * 
 * Tests basic unified-bus module functionality including:
 * - Object creation and initialization
 * - Singleton pattern verification
 * - Configuration system integration
 * - Basic API functionality
 */
class UbFunctionalityTest : public TestCase
{
public:
    UbFunctionalityTest();
    void DoRun() override;
    
private:
    void DoSetup() override;
    void DoTeardown() override;
};

UbFunctionalityTest::UbFunctionalityTest()
    : TestCase("UnifiedBus - Core functionality test")
{
}

void UbFunctionalityTest::DoSetup()
{
    Config::Reset();
    RngSeedManager::SetSeed(12345);
}

void UbFunctionalityTest::DoTeardown()
{
    // Minimal cleanup
    if (!Simulator::IsFinished()) {
        Simulator::Destroy();
    }
}

void UbFunctionalityTest::DoRun()
{
    NS_LOG_FUNCTION(this);
    
    // Test 1: UbTrafficGen singleton
    UbTrafficGen& gen1 = UbTrafficGen::GetInstance();
    UbTrafficGen& gen2 = UbTrafficGen::GetInstance();
    NS_TEST_ASSERT_MSG_EQ(&gen1, &gen2, "UbTrafficGen should be singleton");
    
    // Test 2: Initial state
    NS_TEST_ASSERT_MSG_EQ(gen1.IsCompleted(), true, "UbTrafficGen should be completed initially");
    
    // Test 3: UbApp creation
    Ptr<UbApp> app = CreateObject<UbApp>();
    NS_TEST_ASSERT_MSG_NE(app, nullptr, "UbApp creation should succeed");
    
    // Test 4: Node creation
    NodeContainer nodes;
    nodes.Create(2);
    NS_TEST_ASSERT_MSG_EQ(nodes.GetN(), 2, "Should create 2 nodes");
    
    // Test 5: Configuration setting (without getting)
    Config::SetDefault("ns3::UbApp::EnableMultiPath", BooleanValue(false));
    Config::SetDefault("ns3::UbPort::UbDataRate", StringValue("400Gbps"));
    
    NS_LOG_INFO("All basic tests completed successfully");
}

class UbWriteNotifyTest : public TestCase
{
public:
    UbWriteNotifyTest();

private:
    void DoSetup() override;
    void DoTeardown() override;
    void DoRun() override;
};

UbWriteNotifyTest::UbWriteNotifyTest()
    : TestCase("UnifiedBus - Write_with_notify scheduling test")
{
}

void UbWriteNotifyTest::DoSetup()
{
    Config::Reset();
    Simulator::Destroy();
}

void UbWriteNotifyTest::DoTeardown()
{
    if (!Simulator::IsFinished()) {
        Simulator::Destroy();
    }
}

void UbWriteNotifyTest::DoRun()
{
    NodeContainer nodes;
    nodes.Create(2);

    Ptr<Node> src = nodes.Get(0);
    Ptr<UbController> controller = CreateObject<UbController>();
    src->AggregateObject(controller);
    controller->CreateUbFunction();

    Ptr<UbFunction> ubFunc = controller->GetUbFunction();
    ubFunc->CreateJetty(0, 1, 0);
    Ptr<UbJetty> jetty = ubFunc->GetJetty(0);
    jetty->SetNodeId(src->GetId());
    jetty->GetTransaction()->SetTransactionServiceMode(TransactionServiceMode::ROI);

    Ptr<UbWqe> wqe = ubFunc->CreateWqe(0, 1, 1024, 42, TaOpcode::TA_OPCODE_WRITE_NOTIFY);
    wqe->SetOrderType(OrderType::ORDER_STRONG);
    uint64_t notifyAddr = 0x1000;
    uint64_t notifyData = 0x1234ULL;
    wqe->EnableNotify(notifyAddr, 0x7, notifyData);

    ubFunc->PushWqeToJetty(wqe, 0);

    Ptr<UbWqeSegment> dataSegment = jetty->GetNextWqeSegment();
    NS_TEST_ASSERT_MSG_NE(dataSegment, nullptr, "Data segment should be available");
    NS_TEST_ASSERT_MSG_EQ(dataSegment->IsNotify(), false, "First segment must be data");
    NS_TEST_ASSERT_MSG_EQ(static_cast<uint8_t>(dataSegment->GetType()),
                          static_cast<uint8_t>(TaOpcode::TA_OPCODE_WRITE),
                          "Data segment opcode mismatch");

    Ptr<UbWqeSegment> beforeAck = jetty->GetNextWqeSegment();
    NS_TEST_ASSERT_MSG_EQ(beforeAck, nullptr, "Notify segment must wait for ROI ack");

    bool ackResult = jetty->ProcessWqeSegmentComplete(dataSegment->GetTaSsn());
    NS_TEST_ASSERT_MSG_EQ(ackResult, true, "Ack should be accepted");

    Ptr<UbWqeSegment> notifySegment = jetty->GetNextWqeSegment();
    NS_TEST_ASSERT_MSG_NE(notifySegment, nullptr, "Notify segment should be scheduled after ack");
    NS_TEST_ASSERT_MSG_EQ(notifySegment->IsNotify(), true, "Segment should be notify type");
    NS_TEST_ASSERT_MSG_EQ(static_cast<uint8_t>(notifySegment->GetType()),
                          static_cast<uint8_t>(TaOpcode::TA_OPCODE_WRITE_NOTIFY),
                          "Notify opcode mismatch");
    NS_TEST_ASSERT_MSG_EQ(notifySegment->GetSize(), wqe->GetNotifyLength(), "Notify size mismatch");
    NS_TEST_ASSERT_MSG_EQ(notifySegment->GetNotifyAddress(), notifyAddr, "Notify address mismatch");
    NS_TEST_ASSERT_MSG_EQ(notifySegment->GetNotifyData(), notifyData, "Notify data mismatch");
    NS_TEST_ASSERT_MSG_EQ(wqe->IsNotifyScheduled(), true, "WQE should record notify scheduling");
}

class UbReadSegmentTest : public TestCase
{
public:
    UbReadSegmentTest();

private:
    void DoSetup() override;
    void DoTeardown() override;
    void DoRun() override;
};

UbReadSegmentTest::UbReadSegmentTest()
    : TestCase("UnifiedBus - READ segment generation test")
{
}

void UbReadSegmentTest::DoSetup()
{
    Config::Reset();
    Simulator::Destroy();
}

void UbReadSegmentTest::DoTeardown()
{
    if (!Simulator::IsFinished()) {
        Simulator::Destroy();
    }
}

void UbReadSegmentTest::DoRun()
{
    NodeContainer nodes;
    nodes.Create(1);

    Ptr<Node> node = nodes.Get(0);
    Ptr<UbController> controller = CreateObject<UbController>();
    node->AggregateObject(controller);
    controller->CreateUbFunction();

    Ptr<UbFunction> ubFunc = controller->GetUbFunction();
    ubFunc->CreateJetty(0, 1, 0);
    Ptr<UbJetty> jetty = ubFunc->GetJetty(0);
    jetty->SetNodeId(node->GetId());
    jetty->GetTransaction()->SetTransactionServiceMode(TransactionServiceMode::ROI);

    const uint32_t totalSize = 2 * UB_WQE_TA_SEGMENT_BYTE;
    const uint64_t baseAddr = 0x100000;
    Ptr<UbWqe> wqe = ubFunc->CreateWqe(0, 1, totalSize, 99, TaOpcode::TA_OPCODE_READ);
    wqe->SetOrderType(OrderType::ORDER_RELAX);
    wqe->SetReadAddress(baseAddr);

    ubFunc->PushWqeToJetty(wqe, 0);

    Ptr<UbWqeSegment> firstSegment = jetty->GetNextWqeSegment();
    NS_TEST_ASSERT_MSG_NE(firstSegment, nullptr, "First READ segment should be generated");
    NS_TEST_ASSERT_MSG_EQ(firstSegment->IsReadSegment(), true, "Segment opcode should be READ");
    NS_TEST_ASSERT_MSG_EQ(firstSegment->GetSize(), UB_WQE_TA_SEGMENT_BYTE, "First READ segment length mismatch");
    NS_TEST_ASSERT_MSG_EQ(firstSegment->GetReadAddress(), baseAddr, "First READ address mismatch");
    NS_TEST_ASSERT_MSG_EQ(firstSegment->GetReadOffset(), 0u, "First READ offset mismatch");
    NS_TEST_ASSERT_MSG_EQ(firstSegment->GetPsnSize(), 1u, "READ segment should occupy one PSN");

    Ptr<UbWqeSegment> secondSegment = jetty->GetNextWqeSegment();
    NS_TEST_ASSERT_MSG_NE(secondSegment, nullptr, "Second READ segment should be generated");
    NS_TEST_ASSERT_MSG_EQ(secondSegment->GetReadAddress(), baseAddr + UB_WQE_TA_SEGMENT_BYTE,
                          "Second READ address mismatch");
    NS_TEST_ASSERT_MSG_EQ(secondSegment->GetReadOffset(), UB_WQE_TA_SEGMENT_BYTE,
                          "Second READ offset mismatch");
    NS_TEST_ASSERT_MSG_EQ(secondSegment->GetPsnSize(), 1u, "READ segment PSN size mismatch");

    NS_TEST_ASSERT_MSG_EQ(wqe->IsSentCompleted(), true, "READ WQE should be completely segmented");
}

class UbReadTransportPacketTest : public TestCase
{
public:
    UbReadTransportPacketTest();

private:
    void DoSetup() override;
    void DoTeardown() override;
    void DoRun() override;
};

UbReadTransportPacketTest::UbReadTransportPacketTest()
    : TestCase("UnifiedBus - READ transport packet generation test")
{
}

void UbReadTransportPacketTest::DoSetup()
{
    Config::Reset();
    Simulator::Destroy();
}

void UbReadTransportPacketTest::DoTeardown()
{
    if (!Simulator::IsFinished()) {
        Simulator::Destroy();
    }
}

void UbReadTransportPacketTest::DoRun()
{
    NodeContainer nodes;
    nodes.Create(1);
    Ptr<Node> node = nodes.Get(0);

    Ptr<UbTransportChannel> tp = CreateObject<UbTransportChannel>();
    Ptr<UbCongestionControl> congestionCtrl = UbCongestionControl::Create(UB_DEVICE);
    NS_TEST_ASSERT_MSG_NE(congestionCtrl, nullptr, "Congestion control creation failed");

    tp->SetUbTransport(node->GetId(), 0, 1, 5, 9, 0, 1, 0, 1, NodeIdToIp(0), NodeIdToIp(1), congestionCtrl);

    Ptr<UbWqeSegment> segment = CreateObject<UbWqeSegment>();
    segment->SetSrc(0);
    segment->SetDest(1);
    segment->SetSport(0);
    segment->SetDport(1);
    segment->SetPriority(UB_PRIORITY_DEFAULT);
    segment->SetTaskId(123);
    segment->SetWqeSize(2 * UB_WQE_TA_SEGMENT_BYTE);
    segment->SetJettyNum(0);
    segment->SetTaMsn(0);
    segment->SetTaSsn(7);
    segment->SetTpMsn(11);
    segment->SetPsnStart(0);
    segment->SetType(TaOpcode::TA_OPCODE_READ);
    segment->SetSize(UB_WQE_TA_SEGMENT_BYTE);
    segment->SetReadAddress(0xABCDEF0ULL);
    segment->SetReadOffset(0);

    Ptr<Packet> packet = tp->GenDataPacket(segment, segment->GetSize());
    NS_TEST_ASSERT_MSG_NE(packet, nullptr, "READ request packet generation failed");
    bool hasOnlyHeaders = packet->GetSize() > 0u;
    bool excludesPayload = packet->GetSize() < segment->GetSize();
    NS_TEST_ASSERT_MSG_EQ(hasOnlyHeaders, true, "READ request should include protocol headers");
    NS_TEST_ASSERT_MSG_EQ(excludesPayload, true,
                          "READ request must not carry WQE payload bytes");

    Ptr<Packet> copy = packet->Copy();
    UbDatalinkPacketHeader dlHeader;
    copy->RemoveHeader(dlHeader);
    UbNetworkHeader netHeader;
    copy->RemoveHeader(netHeader);
    Ipv4Header ipHeader;
    copy->RemoveHeader(ipHeader);
    UdpHeader udpHeader;
    copy->RemoveHeader(udpHeader);
    UbTransportHeader tpHeader;
    copy->RemoveHeader(tpHeader);
    UbTransactionHeader taHeader;
    copy->RemoveHeader(taHeader);
    UbMAExtTah maHeader;
    copy->RemoveHeader(maHeader);

    NS_TEST_ASSERT_MSG_EQ(tpHeader.GetLastPacket(), true, "READ request should be contained in one packet");
    NS_TEST_ASSERT_MSG_EQ(taHeader.GetTaOpcode(), static_cast<uint8_t>(TaOpcode::TA_OPCODE_READ),
                          "Transaction opcode mismatch for READ request");
    NS_TEST_ASSERT_MSG_EQ(maHeader.GetLength(), segment->GetSize(), "MA header length mismatch for READ");
    NS_TEST_ASSERT_MSG_EQ(maHeader.GetVirtualAddress(), segment->GetReadAddress(),
                          "MA header address mismatch for READ");
    NS_TEST_ASSERT_MSG_EQ(copy->GetSize(), 0u, "READ request must not include payload");
}

/**
 * @brief Unified-bus test suite
 */
class UbTestSuite : public TestSuite
{
public:
    UbTestSuite();
};

UbTestSuite::UbTestSuite()
    : TestSuite("unified-bus", Type::UNIT)
{
    AddTestCase(new UbFunctionalityTest(), TestCase::Duration::QUICK);
    AddTestCase(new UbWriteNotifyTest(), TestCase::Duration::QUICK);
    AddTestCase(new UbReadSegmentTest(), TestCase::Duration::QUICK);
    AddTestCase(new UbReadTransportPacketTest(), TestCase::Duration::QUICK);
}

// Register the test suite
static UbTestSuite g_ubTestSuite;