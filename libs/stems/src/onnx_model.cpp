// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#include "onnx_model.hpp"

#include <deckcast/base/log.hpp>

#include <onnxruntime_cxx_api.h>

#include <exception>
#include <system_error>
#include <unordered_map>
#include <utility>

namespace dc::stems::detail {

namespace {

/// Gives the ONNX Runtime environment of the process. ONNX Runtime permits only one.
Ort::Env& environment() {
    static Ort::Env env(ORT_LOGGING_LEVEL_WARNING, "deckcast-stems");
    return env;
}

/// Gives the shape of a type, with -1 for dimensions that the model does not fix.
std::vector<std::int64_t> shape_of(const Ort::TypeInfo& info) {
    return info.GetTensorTypeAndShapeInfo().GetShape();
}

}  // namespace

/// The ONNX Runtime objects of a model.
struct OnnxModel::State {
    Ort::Session session{nullptr};
    Ort::MemoryInfo memory{nullptr};
    std::vector<std::string> input_names;
    std::vector<std::string> output_names;
    std::vector<const char*> input_name_ptrs;
    std::vector<const char*> output_name_ptrs;
};

/// Opens a model file.
Result<OnnxModel> OnnxModel::open(const std::filesystem::path& file, const RuntimeOptions& runtime) {
    std::error_code ec;
    if (!std::filesystem::is_regular_file(file, ec)) {
        return fail(ErrorCode::not_found, "The model file " + file.string() + " does not exist");
    }
    try {
        Ort::SessionOptions options;
        options.SetGraphOptimizationLevel(GraphOptimizationLevel::ORT_ENABLE_ALL);
        // The arena keeps the largest working memory of a run until the model closes: about 4 GB
        // for each Demucs model. Without the arena, the memory is released after each run, so
        // the models of a bag do not each keep their peak.
        options.DisableCpuMemArena();
        if (runtime.threads > 0) {
            options.SetIntraOpNumThreads(static_cast<int>(runtime.threads));
        }
        for (const auto& provider : runtime.execution_providers) {
            try {
                options.AppendExecutionProvider(provider, std::unordered_map<std::string, std::string>{});
            } catch (const Ort::Exception& e) {
                log::warning("dc_stems: the execution provider " + provider + " is not available: " + e.what());
            }
        }
        auto state = std::make_unique<State>();
        state->session = Ort::Session(environment(), file.c_str(), options);
        state->memory = Ort::MemoryInfo::CreateCpu(OrtArenaAllocator, OrtMemTypeDefault);
        Ort::AllocatorWithDefaultOptions allocator;
        for (std::size_t i = 0; i < state->session.GetInputCount(); ++i) {
            state->input_names.emplace_back(state->session.GetInputNameAllocated(i, allocator).get());
        }
        for (std::size_t i = 0; i < state->session.GetOutputCount(); ++i) {
            state->output_names.emplace_back(state->session.GetOutputNameAllocated(i, allocator).get());
        }
        for (const auto& name : state->input_names) {
            state->input_name_ptrs.push_back(name.c_str());
        }
        for (const auto& name : state->output_names) {
            state->output_name_ptrs.push_back(name.c_str());
        }
        return OnnxModel(std::move(state));
    } catch (const Ort::Exception& e) {
        return fail(ErrorCode::parse, "ONNX Runtime cannot load " + file.string() + ": " + e.what());
    } catch (const std::exception& e) {
        return fail(ErrorCode::internal, std::string("ONNX Runtime failed: ") + e.what());
    }
}

/// Makes a model from its state.
OnnxModel::OnnxModel(std::unique_ptr<State> state) noexcept : s_(std::move(state)) {}

/// Releases the model.
OnnxModel::~OnnxModel() = default;

/// Moves a model.
OnnxModel::OnnxModel(OnnxModel&& other) noexcept = default;

/// Moves a model into this one.
OnnxModel& OnnxModel::operator=(OnnxModel&& other) noexcept = default;

/// Gives a custom metadata value of the model.
std::optional<std::string> OnnxModel::metadata(const std::string& key) const {
    try {
        Ort::AllocatorWithDefaultOptions allocator;
        const auto meta = s_->session.GetModelMetadata();
        auto value = meta.LookupCustomMetadataMapAllocated(key.c_str(), allocator);
        if (!value) {
            return std::nullopt;
        }
        return std::string(value.get());
    } catch (const Ort::Exception&) {
        return std::nullopt;
    }
}

/// Gives the input count of the model.
std::size_t OnnxModel::input_count() const noexcept {
    return s_->input_names.size();
}

/// Gives the shape of an input.
std::vector<std::int64_t> OnnxModel::input_shape(std::size_t index) const {
    if (index >= s_->input_names.size()) {
        return {};
    }
    return shape_of(s_->session.GetInputTypeInfo(index));
}

/// Gives the shape of an output.
std::vector<std::int64_t> OnnxModel::output_shape(std::size_t index) const {
    if (index >= s_->output_names.size()) {
        return {};
    }
    return shape_of(s_->session.GetOutputTypeInfo(index));
}

/// Runs the model on tensors that the caller owns.
Result<void> OnnxModel::run(std::span<const Tensor> inputs, std::span<const Tensor> outputs) {
    if (inputs.size() != s_->input_names.size() || outputs.size() != s_->output_names.size()) {
        return fail(ErrorCode::internal, "dc_stems: the tensor count does not agree with the model");
    }
    try {
        std::vector<Ort::Value> in;
        std::vector<Ort::Value> out;
        in.reserve(inputs.size());
        out.reserve(outputs.size());
        for (const auto& t : inputs) {
            in.push_back(Ort::Value::CreateTensor<float>(s_->memory, t.data.data(), t.data.size(), t.shape.data(),
                                                         t.shape.size()));
        }
        for (const auto& t : outputs) {
            out.push_back(Ort::Value::CreateTensor<float>(s_->memory, t.data.data(), t.data.size(), t.shape.data(),
                                                          t.shape.size()));
        }
        s_->session.Run(Ort::RunOptions{nullptr}, s_->input_name_ptrs.data(), in.data(), in.size(),
                        s_->output_name_ptrs.data(), out.data(), out.size());
        return {};
    } catch (const Ort::Exception& e) {
        return fail(ErrorCode::internal, std::string("ONNX Runtime failed: ") + e.what());
    } catch (const std::exception& e) {
        return fail(ErrorCode::internal, std::string("ONNX Runtime failed: ") + e.what());
    }
}

}  // namespace dc::stems::detail
