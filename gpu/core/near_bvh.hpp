#pragma once
#include "near_format.hpp"
namespace near_replay {
struct BvhStats {
    std::uint64_t nodes_visited=0, leaves_visited=0, distance_evaluations=0,
        fast_queries=0, tie_fallbacks=0, certificate_fallbacks=0,
        unsupported_fallbacks=0, legacy_fallbacks=0;
};
class BvhIndex {
public:
    explicit BvhIndex(const Group &group);
    bool query(const std::array<double,3>&p,int k_in,int &neighbor,int &k_out,BvhStats &stats) const;
    std::uint64_t memory_bytes() const;
private:
    struct Node {
        std::array<double,3> lo{},hi{};
        int left=-1,right=-1;
        std::uint32_t first=0,count=0;
    };
    const Group *group_;
    std::vector<int> ids_;
    std::array<std::vector<int>,3> inverse_;
    std::vector<Node> nodes_;
    int build(std::uint32_t first,std::uint32_t count);
    double lower_bound(const Node&node,const std::array<double,3>&p) const;
    bool legacy_visit_certificate(int node,double distance,const std::array<double,3>&p) const;
};
}
