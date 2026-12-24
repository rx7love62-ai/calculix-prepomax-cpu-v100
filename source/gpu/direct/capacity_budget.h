#pragma once
#include <algorithm>
#include <cstdint>
#include <stdexcept>
inline uint64_t capacity_budget_bytes(uint64_t free,uint64_t already_owned,uint64_t reserve,uint64_t future,uint64_t cap){
 if(already_owned>UINT64_MAX-free)throw std::runtime_error("Capacity owned/free overflow");
 const uint64_t usable=free+already_owned;
 if(usable<=reserve||usable-reserve<=future)throw std::runtime_error("Capacity device reserves exceed usable memory");
 const uint64_t limit=usable-reserve-future;
 return cap?std::min(limit,cap):limit;
}
inline bool capacity_host_admissible(uint64_t available,uint64_t reserve,uint64_t additional_bound){
 return available>=reserve&&additional_bound<=available-reserve;
}
