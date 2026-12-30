#pragma once
#include "near_format.hpp"
#include <cstdint>
namespace near_replay {
struct FastStats {
    std::uint64_t rounds=0, distances=0, axis_skipped=0,
        equal_minimum_sorts=0, fast_queries=0, fallback_queries=0;
};
/* The group is validated once outside the timed query loop. */
bool validate_index(const Group &g);
/* false means execute the original routine from the original query inputs. */
bool fast_k1(const Group &g,const std::array<double,3> &p,int k_in,
             int &neighbor,int &k_out,FastStats &stats,bool axis_prune=true);
}
