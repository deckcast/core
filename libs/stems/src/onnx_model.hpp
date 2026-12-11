// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#pragma once

/// @file
/// A small wrapper of an ONNX Runtime session: it opens a model, reads its metadata and runs it
/// on float tensors in memory that the caller owns. ONNX Runtime throws exceptions; the wrapper
/// gives Result values instead. The ONNX Runtime headers stay out of the public headers.

#include <deckcast/base/result.hpp>
#include <deckcast/stems/stems.hpp>

#include <cstdint>
#include <filesystem>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <vector>

namespace dc::stems::detail {

/// A float tensor in memory that the caller owns.
struct Tensor {
    std::span<float> data;            ///< The values, in row-major order.
    std::vector<std::int64_t> shape;  ///< The dimensions.
};

/// One open ONNX model.
class OnnxModel {
public:
    /// Opens a model file. Fails with not_found for a missing file and with parse when ONNX
    /// Runtime cannot load it.
    [[nodiscard]] static Result<OnnxModel> open(const std::filesystem::path& file, const RuntimeOptions& runtime);

    /// Releases the model.
    ~OnnxModel();

    /// Moves a model.
    OnnxModel(OnnxModel&& other) noexcept;

    /// Moves a model into this one.
    OnnxModel& operator=(OnnxModel&& other) noexcept;

    OnnxModel(const OnnxModel&) = delete;
    OnnxModel& operator=(const OnnxModel&) = delete;

    /// Gives a custom metadata value of the model, or no value when the model does not have it.
    [[nodiscard]] std::optional<std::string> metadata(const std::string& key) const;

    /// Gives the input count of the model.
    [[nodiscard]] std::size_t input_count() const noexcept;

    /// Gives the shape of an input. A dimension that the model does not fix is -1.
    [[nodiscard]] std::vector<std::int64_t> input_shape(std::size_t index) const;

    /// Gives the shape of an output. A dimension that the model does not fix is -1.
    [[nodiscard]] std::vector<std::int64_t> output_shape(std::size_t index) const;

    /// Runs the model. The inputs and outputs are in the order of the model. The output tensors
    /// must have the size of the model outputs. Fails with internal when ONNX Runtime fails.
    [[nodiscard]] Result<void> run(std::span<const Tensor> inputs, std::span<const Tensor> outputs);

private:
    struct State;

    /// Makes a model from its state. Use open().
    explicit OnnxModel(std::unique_ptr<State> state) noexcept;

    std::unique_ptr<State> s_;
};

}  // namespace dc::stems::detail
