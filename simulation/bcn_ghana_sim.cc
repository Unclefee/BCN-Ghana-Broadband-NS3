/* bcn_ghana_sim.cc
 * NS-3 3.38 simulation: Access Network Bottlenecks in Ghanaian Broadband Networks
 * Scenarios: A=ADSL2+(8Mbps/15ms/DropTail), B=4GLTE(13.17Mbps/25ms/DropTail),
 *            C=FTTH(100Mbps/3ms/CoDel), A_CoDel=ADSL2+ with CoDel AQM
 * TCP variants: NewReno, CUBIC, BBR
 * Flows N: 1, 2, 4, 8, 16
 * Metrics: aggregate goodput, mean RTT, packet loss rate, jitter,
 *          mean FCT, Jain fairness index
 * Output:  results/results_<scenario>_<tcp>_N<n>.csv  (one row per run)
 *          results/summary.csv  (all scenario/variant/N combinations)
 *
 * Build (from ns-3.38 root):
 *   cp /path/to/bcn_ghana_sim.cc scratch/bcn_ghana_sim.cc
 *   ./ns3 build
 *   ./ns3 run "bcn_ghana_sim"
 */

#include "ns3/applications-module.h"
#include "ns3/core-module.h"
#include "ns3/flow-monitor-module.h"
#include "ns3/internet-module.h"
#include "ns3/network-module.h"
#include "ns3/point-to-point-module.h"
#include "ns3/traffic-control-module.h"

#include <cmath>
#include <fstream>
#include <iomanip>
#include <sstream>
#include <string>
#include <vector>

using namespace ns3;

NS_LOG_COMPONENT_DEFINE("BcnGhanaSim");

/* ── Scenario definition ─────────────────────────────────────────────── */
struct Scenario {
    std::string name;       // label for output files
    std::string accRate;    // access link data rate (Mbps string)
    std::string accDelay;   // one-way propagation delay (ms string)
    uint32_t    queuePkts;  // DropTail queue depth (packets)
    bool        useCoDel;   // true → CoDel AQM; false → DropTail
    double      errorRate;  // packet error probability (RateErrorModel)
    double      simTime;    // simulation stop time (seconds)
};

/* ── Helper: build one simulation run ───────────────────────────────── */
struct RunResult {
    double aggGoodputMbps;
    double meanRttMs;
    double meanLossPct;
    double meanJitterMs;
    double meanFctS;
    double jainFairness;
};

RunResult RunScenario(const Scenario& sc, const std::string& tcpType,
                      uint32_t nFlows, uint32_t seed)
{
    // ── Global config ────────────────────────────────────────────────
    RngSeedManager::SetSeed(seed);
    RngSeedManager::SetRun(1);

    Config::SetDefault("ns3::TcpL4Protocol::SocketType",
                       TypeIdValue(TypeId::LookupByName(tcpType)));
    Config::SetDefault("ns3::TcpSocket::SegmentSize",    UintegerValue(1460));
    Config::SetDefault("ns3::TcpSocket::InitialCwnd",    UintegerValue(10));
    Config::SetDefault("ns3::TcpSocket::SndBufSize",     UintegerValue(1 << 23));
    Config::SetDefault("ns3::TcpSocket::RcvBufSize",     UintegerValue(1 << 23));

    // ── Node containers ─────────────────────────────────────────────
    // Topology: clients[0..nFlows-1] → RA → RC → servers[0..nFlows-1]
    NodeContainer clients, servers;
    clients.Create(nFlows);
    servers.Create(nFlows);

    Ptr<Node> RA = CreateObject<Node>();   // access router (DSLAM/eNB/OLT)
    Ptr<Node> RC = CreateObject<Node>();   // ISP core gateway

    // ── IP stack ─────────────────────────────────────────────────────
    InternetStackHelper inet;
    inet.Install(clients);
    inet.Install(servers);
    inet.Install(RA);
    inet.Install(RC);

    // ── Link helpers ─────────────────────────────────────────────────

    // Client-to-RA links (same access tech parameters; bottleneck is RA→RC)
    PointToPointHelper clientLink;
    clientLink.SetDeviceAttribute("DataRate",  StringValue(sc.accRate));
    clientLink.SetChannelAttribute("Delay",    StringValue(sc.accDelay));
    clientLink.SetQueue("ns3::DropTailQueue<Packet>",
                        "MaxSize", StringValue("100p"));  // large − not the bottleneck

    // Bottleneck access link: RA → RC
    PointToPointHelper accLink;
    accLink.SetDeviceAttribute("DataRate",  StringValue(sc.accRate));
    accLink.SetChannelAttribute("Delay",    StringValue(sc.accDelay));
    accLink.SetQueue("ns3::DropTailQueue<Packet>",
                     "MaxSize", StringValue(std::to_string(sc.queuePkts) + "p"));

    // DC fabric: RC → server (10 Gbps, 1 ms)
    PointToPointHelper dcLink;
    dcLink.SetDeviceAttribute("DataRate",  StringValue("10Gbps"));
    dcLink.SetChannelAttribute("Delay",    StringValue("1ms"));
    dcLink.SetQueue("ns3::DropTailQueue<Packet>",
                    "MaxSize", StringValue("1000p"));

    // ── Install client–RA links ──────────────────────────────────────
    std::vector<NetDeviceContainer> clientDevs(nFlows);
    Ipv4AddressHelper addr;
    uint32_t netIdx = 0;

    for (uint32_t i = 0; i < nFlows; ++i) {
        NodeContainer pair(clients.Get(i), RA);
        clientDevs[i] = clientLink.Install(pair);
        std::ostringstream net;
        net << "10." << (netIdx / 256) << "." << (netIdx % 256) << ".0";
        addr.SetBase(net.str().c_str(), "255.255.255.0");
        addr.Assign(clientDevs[i]);
        ++netIdx;
    }

    // ── Install bottleneck RA→RC link ────────────────────────────────
    NetDeviceContainer accDevs = accLink.Install(NodeContainer(RA, RC));

    // Apply RateErrorModel on RA-side device if error rate > 0
    if (sc.errorRate > 0.0) {
        Ptr<RateErrorModel> em = CreateObject<RateErrorModel>();
        em->SetAttribute("ErrorRate",
                         DoubleValue(sc.errorRate));
        em->SetAttribute("ErrorUnit",
                         EnumValue(RateErrorModel::ERROR_UNIT_PACKET));
        accDevs.Get(1)->SetAttribute("ReceiveErrorModel", PointerValue(em));
    }

    // Apply CoDel AQM on RA→RC bottleneck if requested
    TrafficControlHelper tch;
    if (sc.useCoDel) {
        tch.SetRootQueueDisc("ns3::CoDelQueueDisc",
                             "Target",   StringValue("5ms"),
                             "Interval", StringValue("100ms"));
        tch.Install(accDevs);
    }

    addr.SetBase("172.16.0.0", "255.255.255.0");
    addr.Assign(accDevs);
    ++netIdx;

    // ── Install RC→server links ──────────────────────────────────────
    std::vector<NetDeviceContainer> serverDevs(nFlows);
    std::vector<Ipv4InterfaceContainer> serverIfaces(nFlows);
    for (uint32_t i = 0; i < nFlows; ++i) {
        NodeContainer pair(RC, servers.Get(i));
        serverDevs[i] = dcLink.Install(pair);
        std::ostringstream net;
        net << "192.168." << (i / 256) << "." << ((i % 256) * 2 == 0 ? 0 : (i % 256) * 2);
        // simpler: unique /30 subnets
        net.str("");
        net << "192.168." << i << ".0";
        addr.SetBase(net.str().c_str(), "255.255.255.0");
        serverIfaces[i] = addr.Assign(serverDevs[i]);
    }

    // ── Routing ──────────────────────────────────────────────────────
    Ipv4GlobalRoutingHelper::PopulateRoutingTables();

    // ── Applications ─────────────────────────────────────────────────
    uint16_t port = 5001;
    double   simStop = sc.simTime;  // scenario-specific: 120 s for DSL/FTTH, 300 s for LTE
    ApplicationContainer sinkApps, srcApps;

    for (uint32_t i = 0; i < nFlows; ++i) {
        Address sinkAddr(InetSocketAddress(serverIfaces[i].GetAddress(1), port));

        // Sink
        PacketSinkHelper sinkH("ns3::TcpSocketFactory", sinkAddr);
        sinkApps.Add(sinkH.Install(servers.Get(i)));

        // Source: 10 MB BulkSend
        BulkSendHelper srcH("ns3::TcpSocketFactory", sinkAddr);
        srcH.SetAttribute("MaxBytes", UintegerValue(10485760));  // 10 MB
        srcApps.Add(srcH.Install(clients.Get(i)));
    }

    sinkApps.Start(Seconds(0.0));
    sinkApps.Stop(Seconds(simStop));
    srcApps.Start(Seconds(0.1));  // 100 ms stagger to let routes settle
    srcApps.Stop(Seconds(simStop));

    // ── FlowMonitor ──────────────────────────────────────────────────
    FlowMonitorHelper fmh;
    Ptr<FlowMonitor> monitor = fmh.InstallAll();

    Simulator::Stop(Seconds(simStop));
    Simulator::Run();

    monitor->CheckForLostPackets();
    Ptr<Ipv4FlowClassifier> classifier =
        DynamicCast<Ipv4FlowClassifier>(fmh.GetClassifier());
    FlowMonitor::FlowStatsContainer stats = monitor->GetFlowStats();

    // ── Collect per-flow metrics ──────────────────────────────────────
    double totalGoodput  = 0.0;  // bits/s
    double totalRtt      = 0.0;  // seconds (sum)
    double totalLost     = 0.0;  // packets
    double totalTx       = 0.0;  // packets
    double totalJitter   = 0.0;  // seconds (sum of mean jitters)
    double totalFct      = 0.0;  // seconds (sum)
    uint32_t flowCount   = 0;

    // Jain fairness: J = (sum xi)^2 / (n * sum xi^2)
    double sumX  = 0.0;
    double sumX2 = 0.0;

    for (auto& kv : stats) {
        Ipv4FlowClassifier::FiveTuple ft = classifier->FindFlow(kv.first);
        // Only count uplink TCP flows (client→server, dstPort=5001)
        if (ft.destinationPort != port) continue;
        if (kv.second.rxBytes == 0)     continue;

        FlowMonitor::FlowStats& fs = kv.second;

        double duration = fs.timeLastRxPacket.GetSeconds()
                        - fs.timeFirstTxPacket.GetSeconds();
        if (duration <= 0.0) continue;

        double gp = (fs.rxBytes * 8.0) / duration;  // bits/s
        totalGoodput += gp;

        double meanRtt = (fs.rxPackets > 0)
            ? fs.delaySum.GetSeconds() / fs.rxPackets * 2.0
            : 0.0;
        totalRtt   += meanRtt;
        totalLost  += fs.lostPackets;
        totalTx    += (fs.txPackets > 0) ? fs.txPackets : 1;
        totalJitter += (fs.rxPackets > 1)
            ? fs.jitterSum.GetSeconds() / (fs.rxPackets - 1)
            : 0.0;
        totalFct   += duration;

        sumX  += gp;
        sumX2 += gp * gp;
        ++flowCount;
    }

    Simulator::Destroy();

    RunResult r;
    if (flowCount == 0) {
        r = {0, 0, 0, 0, 0, 0};
        return r;
    }

    r.aggGoodputMbps = totalGoodput / 1e6;
    r.meanRttMs      = (totalRtt   / flowCount) * 1000.0;
    r.meanLossPct    = (totalTx > 0) ? (totalLost / totalTx) * 100.0 : 0.0;
    r.meanJitterMs   = (totalJitter / flowCount) * 1000.0;
    r.meanFctS       = totalFct / flowCount;
    r.jainFairness   = (sumX2 > 0.0)
        ? (sumX * sumX) / (flowCount * sumX2)
        : 1.0;

    return r;
}

/* ── Main ────────────────────────────────────────────────────────────── */
int main(int argc, char* argv[])
{
    // Suppress verbose NS-3 logging (set NS_LOG=BcnGhanaSim=info to enable)
    LogComponentEnable("BcnGhanaSim", LOG_LEVEL_INFO);

    // ── Scenario definitions ─────────────────────────────────────────
    std::vector<Scenario> scenarios = {
        // name,       rate,        delay,   qPkts, codel, errorRate, simTime
        {"A_DSL",     "8Mbps",    "15ms",    20,  false, 0.005,     120.0},
        {"A_CoDel",   "8Mbps",    "15ms",    20,  true,  0.005,     120.0},
        {"B_LTE",     "13.17Mbps","25ms",    30,  false, 0.020,     300.0},
        {"C_FTTH",    "100Mbps",  "3ms",     50,  true,  0.001,     120.0},
    };

    std::vector<std::string> tcpTypes = {
        "ns3::TcpNewReno",
        "ns3::TcpCubic",
        "ns3::TcpBbr",
    };

    std::vector<std::string> tcpLabels = {"NewReno", "CUBIC", "BBR"};

    std::vector<uint32_t> flowCounts = {1, 2, 4, 8, 16};
    uint32_t nSeeds = 5;

    // ── Create output directory ──────────────────────────────────────
    system("mkdir -p results");

    // ── Open summary CSV ─────────────────────────────────────────────
    std::ofstream summary("results/summary.csv");
    summary << "Scenario,TCP,N,Goodput_Mbps,RTT_ms,Loss_pct,"
               "Jitter_ms,FCT_s,JainFairness\n";

    // ── Run all combinations ─────────────────────────────────────────
    for (auto& sc : scenarios) {
        for (size_t ti = 0; ti < tcpTypes.size(); ++ti) {
            for (uint32_t N : flowCounts) {
                // Per-run CSV
                std::ostringstream fname;
                fname << "results/run_" << sc.name << "_"
                      << tcpLabels[ti] << "_N" << N << ".csv";
                std::ofstream runFile(fname.str());
                runFile << "Seed,Goodput_Mbps,RTT_ms,Loss_pct,"
                           "Jitter_ms,FCT_s,JainFairness\n";

                // Accumulators for averaging over seeds
                double sumGP=0, sumRtt=0, sumLoss=0,
                       sumJit=0, sumFct=0, sumJain=0;

                for (uint32_t s = 1; s <= nSeeds; ++s) {
                    NS_LOG_INFO("Running: scenario=" << sc.name
                        << " tcp=" << tcpLabels[ti]
                        << " N=" << N << " seed=" << s);

                    RunResult r = RunScenario(sc, tcpTypes[ti], N, s);

                    runFile << s << ","
                            << std::fixed << std::setprecision(4)
                            << r.aggGoodputMbps << ","
                            << r.meanRttMs      << ","
                            << r.meanLossPct    << ","
                            << r.meanJitterMs   << ","
                            << r.meanFctS       << ","
                            << r.jainFairness   << "\n";

                    sumGP   += r.aggGoodputMbps;
                    sumRtt  += r.meanRttMs;
                    sumLoss += r.meanLossPct;
                    sumJit  += r.meanJitterMs;
                    sumFct  += r.meanFctS;
                    sumJain += r.jainFairness;
                }
                runFile.close();

                double inv = 1.0 / nSeeds;
                summary << sc.name << "," << tcpLabels[ti] << "," << N << ","
                        << std::fixed << std::setprecision(4)
                        << sumGP  *inv << ","
                        << sumRtt *inv << ","
                        << sumLoss*inv << ","
                        << sumJit *inv << ","
                        << sumFct *inv << ","
                        << sumJain*inv << "\n";

                NS_LOG_INFO("  → Goodput=" << sumGP*inv << " Mbps"
                    << "  RTT=" << sumRtt*inv << " ms"
                    << "  Loss=" << sumLoss*inv << "%"
                    << "  Jitter=" << sumJit*inv << " ms"
                    << "  FCT=" << sumFct*inv << " s"
                    << "  Jain=" << sumJain*inv);
            }
        }
    }

    summary.close();
    NS_LOG_INFO("=== Simulation complete. Results in results/summary.csv ===");
    return 0;
}
