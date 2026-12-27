#pragma once

#include <compare>
#include <cstddef>
#include <cstdint>
#include <map>
#include <vector>

namespace mr {

// Two draws may share one instanced call when they read the same slice of the
// merged index buffer with the same material bindings and the same pipeline.
// `doubleSided` selects the cull mode, so it is part of the key; callers whose
// pipeline ignores it (the depth-only shadow pass) keep it false to merge more.
// `skinned` picks the palette-driven vertex shader and `morphed` the delta
// shader, so the four combinations never share a batch.
struct InstanceKey
{
    std::uint32_t firstIndex = 0;
    std::uint32_t indexCount = 0;
    std::uint32_t material = 0;
    bool doubleSided = false;
    bool skinned = false;
    bool morphed = false;

    bool operator==(const InstanceKey&) const = default;
    auto operator<=>(const InstanceKey&) const = default;
};

template <typename Payload>
struct InstanceCandidate
{
    InstanceKey key;
    Payload payload;
};

struct InstanceBatch
{
    InstanceKey key;
    std::uint32_t firstInstance = 0;
    std::uint32_t instanceCount = 0;
    // M25: index into the HZB candidate/indirect-command array for opaque
    // instance-group batches; 0xffffffff means draw normally (legacy or shadow).
    std::uint32_t hzbSlot = 0xffffffffu;
    // M25-01: id of the instance group this batch draws from the dynamic ring
    // buffer; 0 marks a static scene batch that reads the persistent stream.
    std::uint32_t group = 0;
};

template <typename Payload>
struct BatchedDraws
{
    std::vector<InstanceBatch> batches;
    // Packed in batch order; batches[i].firstInstance indexes into this array.
    std::vector<Payload> payloads;
};

// Groups candidates by key and packs their payloads so every batch owns one
// contiguous instance range. Keys appear in order of first occurrence, which
// keeps the layout identical between frames that see the same primitive set.
// With `mergeSameKey` false every candidate becomes a batch of one, preserving
// the incoming order — that is the path used for blended draws, where the
// far-to-near sequence must not be disturbed, and for the --no-instancing
// comparison run.
template <typename Payload>
BatchedDraws<Payload> makeBatches(
    const std::vector<InstanceCandidate<Payload>>& candidates,
    bool mergeSameKey)
{
    BatchedDraws<Payload> result;
    result.batches.reserve(candidates.size());
    result.payloads.reserve(candidates.size());

    if (mergeSameKey) {
        // Candidate rows are collected per key first, then written out batch by
        // batch: pushing them straight into `payloads` would leave a batch's
        // range holding another material's transform whenever keys interleave.
        std::map<InstanceKey, std::size_t> batchIndexOf;
        std::vector<std::vector<std::size_t>> candidateIndicesByBatch;
        for (std::size_t index = 0; index < candidates.size(); ++index) {
            const auto [it, inserted] =
                batchIndexOf.emplace(candidates[index].key, result.batches.size());
            if (inserted) {
                result.batches.push_back(InstanceBatch{ candidates[index].key, 0u, 0u });
                candidateIndicesByBatch.emplace_back();
            }
            candidateIndicesByBatch[it->second].push_back(index);
        }

        for (std::size_t batch = 0; batch < result.batches.size(); ++batch) {
            const std::vector<std::size_t>& indices = candidateIndicesByBatch[batch];
            result.batches[batch].firstInstance = static_cast<std::uint32_t>(result.payloads.size());
            result.batches[batch].instanceCount = static_cast<std::uint32_t>(indices.size());
            for (const std::size_t index : indices) {
                result.payloads.push_back(candidates[index].payload);
            }
        }
        return result;
    }

    for (const InstanceCandidate<Payload>& candidate : candidates) {
        result.batches.push_back(InstanceBatch{
            candidate.key,
            static_cast<std::uint32_t>(result.payloads.size()),
            1u,
        });
        result.payloads.push_back(candidate.payload);
    }
    return result;
}

// Shifts every batch range so a region can be appended to an instance buffer
// that already holds earlier regions.
inline void offsetBatchInstances(std::vector<InstanceBatch>& batches, std::uint32_t offset)
{
    for (InstanceBatch& batch : batches) {
        batch.firstInstance += offset;
    }
}

}
