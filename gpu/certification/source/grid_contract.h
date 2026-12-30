#pragma once
#include <cstdint>
#include <cstddef>

namespace ccx_cert {
// Local named Windows mapping. Each component's active nodes are packed x
// fastest, then y, then z. The three component arrays follow consecutively.
// map[k] is the zero-based equation index in the original CalculiX matrix.
#pragma pack(push, 1)
struct GridHeader {
    char magic[8];                    // "CCXFD01" including terminating NUL
    std::int32_t total_n;
    std::int32_t full_nodes[3];       // x, y, z before removing endpoints
    std::int32_t ends[3][3];         // [displacement][axis], bit 0 low, bit 1 high
    double spacing[3];
    double lambda;
    double mu;
};
#pragma pack(pop)
static_assert(sizeof(GridHeader) == 100 && offsetof(GridHeader, spacing) == 60);
}

