// CPS-2 Feistel Opcode Decryption
// Algorithm and S-box tables based on MAME's BSD-3-Clause cps2crypt.cpp
// (Copyright Paul Leaman, Andreas Naive, Nicola Salmoria, Charles MacDonald).

#include "xmvsf/core/cps2_crypt.hpp"

#include <cassert>
#include <stdexcept>

namespace xmvsf::core {

namespace {

constexpr int kFn1GroupA[8] = {10, 4, 6, 7, 2, 13, 15, 14};
constexpr int kFn1GroupB[8] = {0, 1, 3, 5, 8, 9, 11, 12};

constexpr int kFn2GroupA[8] = {6, 0, 2, 13, 1, 4, 14, 7};
constexpr int kFn2GroupB[8] = {3, 5, 9, 10, 8, 15, 12, 11};

struct Sbox {
    u8 table[64];
    int inputs[6];
    int outputs[2];

    [[nodiscard]] constexpr u8 extract_inputs(u32 val) const noexcept {
        u32 res = 0;
        for (int i = 0; i < 6; ++i) {
            if (inputs[i] >= 0) {
                res |= bit(val, inputs[i]) << i;
            }
        }
        return static_cast<u8>(res);
    }
};

class OptimisedSbox {
public:
    void optimise(const Sbox& in) noexcept {
        for (u32 i = 0; i < 256; ++i) {
            input_lookup_[i] = in.extract_inputs(i);
        }
        for (u32 i = 0; i < 64; ++i) {
            const u8 o = in.table[i];
            u8 out = 0;
            if (o & 1u) out |= static_cast<u8>(1u << in.outputs[0]);
            if (o & 2u) out |= static_cast<u8>(1u << in.outputs[1]);
            output_[i] = out;
        }
    }

    [[nodiscard]] u8 fn(u8 in, u32 key) const noexcept {
        return output_[input_lookup_[in] ^ (key & 0x3Fu)];
    }

private:
    u8 input_lookup_[256]{};
    u8 output_[64]{};
};

constexpr Sbox kFn1R1Boxes[4] = {
    {
        {
            0,2,2,0,1,0,1,1,3,2,0,3,0,3,1,2,1,1,1,2,1,3,2,2,2,3,3,2,1,1,1,2,
            2,2,0,0,3,1,3,1,1,1,3,0,0,1,0,0,1,2,2,1,2,3,2,2,2,3,1,3,2,0,1,3,
        },
        {3, 4, 5, 6, -1, -1},
        {3, 6}
    },
    {
        {
            3,0,2,2,2,1,1,1,1,2,1,0,0,0,2,3,2,3,1,3,0,0,0,2,1,2,2,3,0,3,3,3,
            0,1,3,2,3,3,3,1,1,1,1,2,0,1,2,1,3,2,3,1,1,3,2,2,2,3,1,3,2,3,0,0,
        },
        {0, 1, 2, 4, 7, -1},
        {2, 7}
    },
    {
        {
            3,0,3,1,1,0,2,2,3,1,2,0,3,3,2,3,0,1,0,1,2,3,0,2,0,2,0,1,0,0,1,0,
            2,3,1,2,1,0,2,0,2,1,0,1,0,2,1,0,3,1,2,3,1,3,1,1,1,2,0,2,2,0,0,0,
        },
        {0, 1, 2, 3, 6, 7},
        {0, 1}
    },
    {
        {
            3,2,0,3,0,2,2,1,1,2,3,2,1,3,2,1,2,2,1,3,3,2,1,0,1,0,1,3,0,0,0,2,
            2,1,0,1,0,1,0,1,3,1,1,2,2,3,2,0,3,3,2,0,2,1,3,3,0,0,3,0,1,1,3,3,
        },
        {0, 1, 3, 5, 6, 7},
        {4, 5}
    },
};

constexpr Sbox kFn1R2Boxes[4] = {
    {
        {
            3,3,2,0,3,0,3,1,0,3,0,1,0,2,1,3,1,3,0,3,3,1,3,3,3,2,3,2,2,3,1,2,
            0,2,2,1,0,1,2,0,3,3,0,1,3,2,1,2,3,0,1,3,0,1,2,2,1,2,1,2,0,1,3,0,
        },
        {0, 1, 2, 3, 6, -1},
        {1, 6}
    },
    {
        {
            1,2,3,2,1,3,0,1,1,0,2,0,0,2,3,2,3,3,0,1,2,2,1,0,1,0,1,2,3,2,1,3,
            2,2,2,0,1,0,2,3,2,1,2,1,2,1,0,3,0,1,2,3,1,2,1,3,2,0,3,2,3,0,2,0,
        },
        {2, 4, 5, 6, 7, -1},
        {5, 7}
    },
    {
        {
            0,1,0,2,1,1,0,1,0,2,2,2,1,3,0,0,1,1,3,1,2,2,2,3,1,0,3,3,3,2,2,2,
            1,1,3,0,3,1,3,0,1,3,3,2,1,1,0,0,1,2,2,2,1,1,1,2,2,0,0,3,2,3,1,3,
        },
        {1, 2, 3, 4, 5, 7},
        {0, 3}
    },
    {
        {
            2,1,0,3,3,3,2,0,1,2,1,1,1,0,3,1,1,3,3,0,1,2,1,0,0,0,3,0,3,0,3,0,
            1,3,3,3,0,3,2,0,2,1,2,2,2,1,1,3,0,1,0,1,0,1,1,1,1,3,1,0,1,2,3,3,
        },
        {0, 1, 3, 4, 6, 7},
        {2, 4}
    },
};

constexpr Sbox kFn1R3Boxes[4] = {
    {
        {
            0,0,0,3,3,1,1,0,2,0,2,0,0,0,3,2,0,1,2,3,2,2,1,0,3,0,0,0,0,0,2,3,
            3,0,0,1,1,2,3,3,0,1,3,2,0,1,3,3,2,0,0,1,0,2,0,0,0,3,1,3,3,3,3,3,
        },
        {0, 1, 5, 6, 7, -1},
        {0, 5}
    },
    {
        {
            2,3,2,3,0,2,3,0,2,2,3,0,3,2,0,2,1,0,2,3,1,1,1,0,0,1,0,2,1,2,2,1,
            3,0,2,1,2,3,3,0,3,2,3,1,0,2,1,0,1,2,2,3,0,2,1,3,1,3,0,2,1,1,1,3,
        },
        {2, 3, 4, 6, 7, -1},
        {6, 7}
    },
    {
        {
            3,0,2,1,1,3,1,2,2,1,2,2,2,0,0,1,2,3,1,0,2,0,0,2,3,1,2,0,0,0,3,0,
            2,1,1,2,0,0,1,2,3,1,1,2,0,1,3,0,3,1,1,0,0,2,3,0,0,0,0,3,2,0,0,0,
        },
        {0, 2, 3, 4, 5, 6},
        {1, 4}
    },
    {
        {
            0,1,0,0,2,1,3,2,3,3,2,1,0,1,1,1,1,1,0,3,3,1,1,0,0,2,2,1,0,3,3,2,
            1,3,3,0,3,0,2,1,1,2,3,2,2,2,1,0,0,3,3,3,2,2,3,1,0,2,3,0,3,1,1,0,
        },
        {0, 1, 2, 3, 5, 7},
        {2, 3}
    },
};

constexpr Sbox kFn1R4Boxes[4] = {
    {
        {
            1,1,1,1,1,0,1,3,3,2,3,0,1,2,0,2,3,3,0,1,2,1,2,3,0,3,2,3,2,0,1,2,
            0,1,0,3,2,1,3,2,3,1,2,3,2,0,1,2,2,0,0,0,2,1,3,0,3,1,3,0,1,3,3,0,
        },
        {1, 2, 3, 4, 5, 7},
        {0, 4}
    },
    {
        {
            3,0,0,0,0,1,0,2,3,3,1,3,0,3,1,2,2,2,3,1,0,0,2,0,1,0,2,2,3,3,0,0,
            1,1,3,0,2,3,0,3,0,3,0,2,0,2,0,1,0,3,0,1,3,1,1,0,0,1,3,3,2,2,1,0,
        },
        {0, 1, 2, 3, 5, 6},
        {1, 3}
    },
    {
        {
            0,1,1,2,0,1,3,1,2,0,3,2,0,0,3,0,3,0,1,2,2,3,3,2,3,2,0,1,0,0,1,0,
            3,0,2,3,0,2,2,2,1,1,0,2,2,0,0,1,2,1,1,1,2,3,0,3,1,2,3,3,1,1,3,0,
        },
        {0, 2, 4, 5, 6, 7},
        {2, 6}
    },
    {
        {
            0,1,2,2,0,1,0,3,2,2,1,1,3,2,0,2,0,1,3,3,0,2,2,3,3,2,0,0,2,1,3,3,
            1,1,1,3,1,2,1,1,0,3,3,2,3,2,3,0,3,1,0,0,3,0,0,0,2,2,2,1,2,3,0,0,
        },
        {0, 1, 3, 4, 6, 7},
        {5, 7}
    },
};

constexpr Sbox kFn2R1Boxes[4] = {
    {
        {
            2,0,2,0,3,0,0,3,1,1,0,1,3,2,0,1,2,0,1,2,0,2,0,2,2,2,3,0,2,1,3,0,
            0,1,0,1,2,2,3,3,0,3,0,2,3,0,1,2,1,1,0,2,0,3,1,1,2,2,1,3,1,1,3,1,
        },
        {0, 3, 4, 5, 7, -1},
        {6, 7}
    },
    {
        {
            1,1,0,3,0,2,0,1,3,0,2,0,1,1,0,0,1,3,2,2,0,2,2,2,2,0,1,3,3,3,1,1,
            1,3,1,3,2,2,2,2,2,2,0,1,0,1,1,2,3,1,1,2,0,3,3,3,2,2,3,1,1,1,3,0,
        },
        {1, 2, 3, 4, 6, -1},
        {3, 5}
    },
    {
        {
            1,0,2,2,3,3,3,3,1,2,2,1,0,1,2,1,1,2,3,1,2,0,0,1,2,3,1,2,0,0,0,2,
            2,0,1,1,0,0,2,0,0,0,2,3,2,3,0,1,3,0,0,0,2,3,2,0,1,3,2,1,3,1,1,3,
        },
        {1, 2, 4, 5, 6, 7},
        {1, 4}
    },
    {
        {
            1,3,3,0,3,2,3,1,3,2,1,1,3,3,2,1,2,3,0,3,1,0,0,2,3,0,0,0,3,3,0,1,
            2,3,0,0,0,1,2,1,3,0,0,1,0,2,2,2,3,3,1,2,1,3,0,0,0,3,0,1,3,2,2,0,
        },
        {0, 2, 3, 5, 6, 7},
        {0, 2}
    },
};

constexpr Sbox kFn2R2Boxes[4] = {
    {
        {
            3,1,3,0,3,0,3,1,3,0,0,1,1,3,0,3,1,1,0,1,2,3,2,3,3,1,2,2,2,0,2,3,
            2,2,2,1,1,3,3,0,3,1,2,1,1,1,0,2,0,3,3,0,0,2,0,0,1,1,2,1,2,1,1,0,
        },
        {0, 2, 4, 6, -1, -1},
        {4, 6}
    },
    {
        {
            0,3,0,3,3,2,1,2,3,1,1,1,2,0,2,3,0,3,1,2,2,1,3,3,3,2,1,2,2,0,1,0,
            2,3,0,1,2,0,1,1,2,0,2,1,2,0,2,3,3,1,0,2,3,3,0,3,1,1,3,0,0,1,2,0,
        },
        {1, 3, 4, 5, 6, 7},
        {0, 3}
    },
    {
        {
            0,0,2,1,3,2,1,0,1,2,2,2,1,1,0,3,1,2,2,3,2,1,1,0,3,0,0,1,1,2,3,1,
            3,3,2,2,1,0,1,1,1,2,0,1,2,3,0,3,3,0,3,2,2,0,2,2,1,2,3,2,1,0,2,1,
        },
        {0, 1, 3, 4, 5, 7},
        {1, 7}
    },
    {
        {
            0,2,1,2,0,2,2,0,1,3,2,0,3,2,3,0,3,3,2,3,1,2,3,1,2,2,0,0,2,2,1,2,
            2,3,3,3,1,1,0,0,0,3,2,0,3,2,3,1,1,1,1,0,1,0,1,3,0,0,1,2,2,3,2,0,
        },
        {1, 2, 3, 5, 6, 7},
        {2, 5}
    },
};

constexpr Sbox kFn2R3Boxes[4] = {
    {
        {
            2,1,2,1,2,3,1,3,2,2,1,3,3,0,0,1,0,2,0,3,3,1,0,0,1,1,0,2,3,2,1,2,
            1,1,2,1,1,3,2,2,0,2,2,3,3,3,2,0,0,0,0,0,3,3,3,0,1,2,1,0,2,3,3,1,
        },
        {2, 3, 4, 6, -1, -1},
        {3, 5}
    },
    {
        {
            3,2,3,3,1,0,3,0,2,0,1,1,1,0,3,0,3,1,3,1,0,1,2,3,2,2,3,2,0,1,1,2,
            3,0,0,2,1,0,0,2,2,0,1,0,0,2,0,0,1,3,1,3,2,0,3,3,1,0,2,2,2,3,0,0,
        },
        {0, 1, 3, 5, 7, -1},
        {0, 2}
    },
    {
        {
            2,2,1,0,2,3,3,0,0,0,1,3,1,2,3,2,2,3,1,3,0,3,0,3,3,2,2,1,0,0,0,2,
            1,2,2,2,0,0,1,2,0,1,3,0,2,3,2,1,3,2,2,2,3,1,3,0,2,0,2,1,0,3,3,1,
        },
        {0, 1, 2, 3, 5, 7},
        {1, 6}
    },
    {
        {
            1,2,3,2,0,2,1,3,3,1,0,1,1,2,2,0,0,1,1,1,2,1,1,2,0,1,3,3,1,1,1,2,
            3,3,1,0,2,1,1,1,2,1,0,0,2,2,3,2,3,2,2,0,2,2,3,3,0,2,3,0,2,2,1,1,
        },
        {0, 2, 4, 5, 6, 7},
        {4, 7}
    },
};

constexpr Sbox kFn2R4Boxes[4] = {
    {
        {
            2,0,1,1,2,1,3,3,1,1,1,2,0,1,0,2,0,1,2,0,2,3,0,2,3,3,2,2,3,2,0,1,
            3,0,2,0,2,3,1,3,2,0,0,1,1,2,3,1,1,1,0,1,2,0,3,3,1,1,1,3,3,1,1,0,
        },
        {0, 1, 3, 6, 7, -1},
        {0, 3}
    },
    {
        {
            1,2,2,1,0,3,3,1,0,2,2,2,1,0,1,0,1,1,0,1,0,2,1,0,2,1,0,2,3,2,3,3,
            2,2,1,2,2,3,1,3,3,3,0,1,0,1,3,0,0,0,1,2,0,3,3,2,3,2,1,3,2,1,0,2,
        },
        {0, 1, 2, 4, 5, 6},
        {4, 7}
    },
    {
        {
            2,3,2,1,3,2,3,0,0,2,1,1,0,0,3,2,3,1,0,1,2,2,2,1,3,2,2,1,0,2,1,2,
            0,3,1,0,0,3,1,1,3,3,2,0,1,0,1,3,0,0,1,2,1,2,3,2,1,0,0,3,2,1,1,3,
        },
        {0, 2, 3, 4, 5, 7},
        {1, 2}
    },
    {
        {
            2,0,0,3,2,2,2,1,3,3,1,1,2,0,0,3,1,0,3,2,1,0,2,0,3,2,2,3,2,0,3,0,
            1,3,0,2,2,1,3,3,0,1,0,3,1,1,3,2,0,3,0,2,3,2,1,3,2,3,0,0,1,3,2,1,
        },
        {2, 3, 4, 5, 6, 7},
        {5, 6}
    },
};

[[nodiscard]] inline u8 fn_round(u8 in, const OptimisedSbox* sboxes, u32 key) noexcept {
    return static_cast<u8>(
        sboxes[0].fn(in, key >> 0) |
        sboxes[1].fn(in, key >> 6) |
        sboxes[2].fn(in, key >> 12) |
        sboxes[3].fn(in, key >> 18));
}

void expand_1st_key(u32 (&dstkey)[4], const std::array<u32, 2>& srckey) noexcept {
    static constexpr int bits[96] = {
        33, 58, 49, 36,  0, 31,
        22, 30,  3, 16,  5, 53,
        10, 41, 23, 19, 27, 39,
        43,  6, 34, 12, 61, 21,
        48, 13, 32, 35,  6, 42,
        43, 14, 21, 41, 52, 25,
        18, 47, 46, 37, 57, 53,
        20,  8, 55, 54, 59, 60,
        27, 33, 35, 18,  8, 15,
        63,  1, 50, 44, 16, 46,
         5,  4, 45, 51, 38, 25,
        13, 11, 62, 29, 48,  2,
        59, 61, 62, 56, 51, 57,
        54,  9, 24, 63, 22,  7,
        26, 42, 45, 40, 23, 14,
         2, 31, 52, 28, 44, 17,
    };
    dstkey[0] = dstkey[1] = dstkey[2] = dstkey[3] = 0;
    for (int i = 0; i < 96; ++i) {
        dstkey[i / 24] |= bit(srckey[static_cast<std::size_t>(bits[i] / 32)], bits[i] % 32) << (i % 24);
    }
}

void expand_2nd_key(u32 (&dstkey)[4], const u32 (&srckey)[2]) noexcept {
    static constexpr int bits[96] = {
        34,  9, 32, 24, 44, 54,
        38, 61, 47, 13, 28,  7,
        29, 58, 18,  1, 20, 60,
        15,  6, 11, 43, 39, 19,
        63, 23, 16, 62, 54, 40,
        31,  3, 56, 61, 17, 25,
        47, 38, 55, 57,  5,  4,
        15, 42, 22,  7,  2, 19,
        46, 37, 29, 39, 12, 30,
        49, 57, 31, 41, 26, 27,
        24, 36, 11, 63, 33, 16,
        56, 62, 48, 60, 59, 32,
        12, 30, 53, 48, 10,  0,
        50, 35,  3, 59, 14, 49,
        51, 45, 44,  2, 21, 33,
        55, 52, 23, 28,  8, 26,
    };
    dstkey[0] = dstkey[1] = dstkey[2] = dstkey[3] = 0;
    for (int i = 0; i < 96; ++i) {
        dstkey[i / 24] |= bit(srckey[bits[i] / 32], bits[i] % 32) << (i % 24);
    }
}

void expand_subkey(u32 (&subkey)[2], u16 seed) noexcept {
    static constexpr int bits[64] = {
         5, 10, 14,  9,  4,  0, 15,  6,  1,  8,  3,  2, 12,  7, 13, 11,
         5, 12,  7,  2, 13, 11,  9, 14,  4,  1,  6, 10,  8,  0, 15,  3,
         4, 10,  2,  0,  6,  9, 12,  1, 11,  7, 15,  8, 13,  5, 14,  3,
        14, 11, 12,  7,  4,  5,  2, 10,  1, 15,  0,  9,  8,  6, 13,  3,
    };
    subkey[0] = 0;
    subkey[1] = 0;
    for (int i = 0; i < 64; ++i) {
        subkey[i / 32] |= bit(seed, bits[i]) << (i % 32);
    }
}

[[nodiscard]] inline u8 gather_bits8(u16 val, const int (&indices)[8]) noexcept {
    u8 out = 0;
    for (int i = 0; i < 8; ++i) {
        out |= static_cast<u8>(bit(val, indices[i]) << i);
    }
    return out;
}

[[nodiscard]] u16 feistel(
    u16 val,
    const int (&bitsA)[8],
    const int (&bitsB)[8],
    const OptimisedSbox* boxes1,
    const OptimisedSbox* boxes2,
    const OptimisedSbox* boxes3,
    const OptimisedSbox* boxes4,
    u32 key1,
    u32 key2,
    u32 key3,
    u32 key4) noexcept {
    u8 l = gather_bits8(val, bitsB);
    u8 r = gather_bits8(val, bitsA);

    l ^= fn_round(r, boxes1, key1);
    r ^= fn_round(l, boxes2, key2);
    l ^= fn_round(r, boxes3, key3);
    r ^= fn_round(l, boxes4, key4);

    u16 res = 0;
    for (int i = 0; i < 8; ++i) {
        res |= static_cast<u16>(bit(l, i) << bitsA[i]);
        res |= static_cast<u16>(bit(r, i) << bitsB[i]);
    }
    return res;
}

void optimise_sboxes(OptimisedSbox* out, const Sbox (&in)[4]) noexcept {
    for (int i = 0; i < 4; ++i) {
        out[i].optimise(in[i]);
    }
}

} // namespace

Cps2KeyInfo parse_cps2_key(std::span<const u8, 20> raw_key) noexcept {
    std::array<u16, 10> decoded{};
    for (int b = 0; b < 10 * 16; ++b) {
        const int bit_idx = (317 - b) % 160;
        if ((raw_key[static_cast<std::size_t>(bit_idx / 8)] >> ((bit_idx ^ 7) % 8)) & 1u) {
            decoded[static_cast<std::size_t>(b / 16)] |= static_cast<u16>(0x8000u >> (b % 16));
        }
    }

    Cps2KeyInfo info{};
    info.master_key[0] = (static_cast<u32>(decoded[0]) << 16) | decoded[1];
    info.master_key[1] = (static_cast<u32>(decoded[2]) << 16) | decoded[3];
    info.watchdog[0] = decoded[6];
    info.watchdog[1] = decoded[5];
    info.watchdog[2] = decoded[4];
    info.obj_output_hi = decoded[7];
    info.raw_word8 = decoded[8];
    info.raw_word9 = decoded[9];

    if (decoded[9] == 0xFFFFu) {
        info.lower_byte = 0xFF0000u;
        info.upper_byte = 0xFFFFFFu;
    } else {
        info.lower_byte = 0u;
        info.upper_byte = (((static_cast<u32>(~decoded[9]) & 0x3FFu) << 14) | 0x3FFFu) + 1u;
    }
    return info;
}

void cps2_decrypt_opcodes(
    std::span<const u16> rom_words,
    std::span<u16> dec_words,
    const Cps2KeyInfo& key_info) {
    if (rom_words.size() != dec_words.size()) {
        throw std::invalid_argument("cps2_decrypt_opcodes: input and output spans must have equal size");
    }

    OptimisedSbox sboxes1[16];
    optimise_sboxes(&sboxes1[0], kFn1R1Boxes);
    optimise_sboxes(&sboxes1[4], kFn1R2Boxes);
    optimise_sboxes(&sboxes1[8], kFn1R3Boxes);
    optimise_sboxes(&sboxes1[12], kFn1R4Boxes);

    OptimisedSbox sboxes2[16];
    optimise_sboxes(&sboxes2[0], kFn2R1Boxes);
    optimise_sboxes(&sboxes2[4], kFn2R2Boxes);
    optimise_sboxes(&sboxes2[8], kFn2R3Boxes);
    optimise_sboxes(&sboxes2[12], kFn2R4Boxes);

    u32 key1[4];
    expand_1st_key(key1, key_info.master_key);
    key1[0] ^= bit(key1[0], 1) << 4;
    key1[0] ^= bit(key1[0], 2) << 5;
    key1[0] ^= bit(key1[0], 8) << 11;
    key1[1] ^= bit(key1[1], 0) << 5;
    key1[1] ^= bit(key1[1], 8) << 11;
    key1[2] ^= bit(key1[2], 1) << 5;
    key1[2] ^= bit(key1[2], 8) << 11;

    const std::size_t lower_word = key_info.lower_byte / 2u;
    const std::size_t upper_word = key_info.upper_byte / 2u;
    const std::size_t total_words = rom_words.size();

    for (u32 i = 0; i < 0x10000u; ++i) {
        const u16 seed = feistel(
            static_cast<u16>(i), kFn1GroupA, kFn1GroupB,
            &sboxes1[0], &sboxes1[4], &sboxes1[8], &sboxes1[12],
            key1[0], key1[1], key1[2], key1[3]);

        u32 subkey[2];
        expand_subkey(subkey, seed);
        subkey[0] ^= key_info.master_key[0];
        subkey[1] ^= key_info.master_key[1];

        u32 key2[4];
        expand_2nd_key(key2, subkey);
        key2[0] ^= bit(key2[0], 0) << 5;
        key2[0] ^= bit(key2[0], 6) << 11;
        key2[1] ^= bit(key2[1], 0) << 5;
        key2[1] ^= bit(key2[1], 1) << 4;
        key2[2] ^= bit(key2[2], 2) << 5;
        key2[2] ^= bit(key2[2], 3) << 4;
        key2[2] ^= bit(key2[2], 7) << 11;
        key2[3] ^= bit(key2[3], 1) << 5;

        for (std::size_t a = i; a < total_words; a += 0x10000u) {
            if (a >= lower_word && a <= upper_word) {
                dec_words[a] = feistel(
                    rom_words[a], kFn2GroupA, kFn2GroupB,
                    &sboxes2[0], &sboxes2[4], &sboxes2[8], &sboxes2[12],
                    key2[0], key2[1], key2[2], key2[3]);
            } else {
                dec_words[a] = rom_words[a];
            }
        }
    }
}

} // namespace xmvsf::core
