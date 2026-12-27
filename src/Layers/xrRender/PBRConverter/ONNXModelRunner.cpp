#include "stdafx.h"
#include "ONNXModelRunner.h"
#include "xrCore/FS.h"

#include <algorithm>
#include <cmath>
#include <complex>
#include <numeric>
#include <thread>
#include <unordered_map>

#ifdef USE_AI_PBR
#include <onnxruntime_cxx_api.h>
#include <filesystem>

namespace xray::render::pbr {

std::unique_ptr<Ort::Env> ONNXModelRunner::env_;
bool ONNXModelRunner::env_initialized_ = false;

Tensor Tensor::Create(u32 batch, u32 channels, u32 height, u32 width) {
    Tensor tensor;
    tensor.shape = {
        static_cast<int64_t>(batch),
        static_cast<int64_t>(channels),
        static_cast<int64_t>(height),
        static_cast<int64_t>(width)
    };
    const size_t total_size = batch * channels * height * width;
    tensor.data.resize(total_size, 0.0f);
    return tensor;
}

Tensor Tensor::FromImageData(const u8* pixels, u32 width, u32 height, u32 channels) {
    Msg("~ [Tensor::FromImageData] Creating tensor from image: width=%u, height=%u, channels=%u",
        width, height, channels);
    Msg("~   Will create tensor shape: [1, %u, %u, %u] (NCHW)", channels, height, width);

    Tensor tensor = Create(1, channels, height, width);

    for (u32 c = 0; c < channels; ++c) {
        for (u32 h = 0; h < height; ++h) {
            for (u32 w = 0; w < width; ++w) {
                const u32 src_idx = (h * width + w) * channels + c;
                const u32 dst_idx = c * height * width + h * width + w;
                tensor.data[dst_idx] = static_cast<float>(pixels[src_idx]) / 255.0f;
            }
        }
    }

    return tensor;
}

xr_vector<u8> Tensor::ToImageData(bool apply_sigmoid) const {
    const u32 C = channels();
    const u32 H = height();
    const u32 W = width();

    xr_vector<u8> pixels(C * H * W);

    float min_val = FLT_MAX, max_val = -FLT_MAX, sum_val = 0.0f;
    for (const float& val : data) {
        min_val = std::min(min_val, val);
        max_val = std::max(max_val, val);
        sum_val += val;
    }
    float mean_val = sum_val / static_cast<float>(data.size());

    Msg("~ [Tensor::ToImageData] Shape: [%u,%u,%u,%u], Range: [%.4f, %.4f], Mean: %.4f, Sigmoid: %s",
        batch(), C, H, W, min_val, max_val, mean_val, apply_sigmoid ? "YES" : "NO");

    for (u32 c = 0; c < C; ++c) {
        for (u32 h = 0; h < H; ++h) {
            for (u32 w = 0; w < W; ++w) {
                const u32 src_idx = c * H * W + h * W + w;
                const u32 dst_idx = (h * W + w) * C + c;

                float value = data[src_idx];

                if (apply_sigmoid) {
                    value = 1.0f / (1.0f + std::exp(-value));
                }

                value = std::clamp(value, 0.0f, 1.0f);
                pixels[dst_idx] = static_cast<u8>(value * 255.0f);
            }
        }
    }

    return pixels;
}

static void ORT_API_CALL ONNXLoggerCallback(void* param, OrtLoggingLevel severity, const char* category,
                                             const char* logger_id, const char* code_location, const char* message) {
    const char* prefix = "";
    switch (severity) {
        case ORT_LOGGING_LEVEL_VERBOSE:
            prefix = "~";
            break;
        case ORT_LOGGING_LEVEL_INFO:
            prefix = "*";
            break;
        case ORT_LOGGING_LEVEL_WARNING:
            prefix = "!";
            break;
        case ORT_LOGGING_LEVEL_ERROR:
        case ORT_LOGGING_LEVEL_FATAL:
            prefix = "!!!";
            break;
    }

    if (category && category[0] != '\0' && severity >= ORT_LOGGING_LEVEL_ERROR) {
        Msg("%s [%s] %s", prefix, category, message);
    }
}

bool ONNXModelRunner::InitializeEnvironment() {
    if (env_initialized_) {
        return true;
    }

    try {
        OrtLoggingFunction logging_function = ONNXLoggerCallback;
        env_ = std::make_unique<Ort::Env>(
            ORT_LOGGING_LEVEL_ERROR,
            "OpenXRay_PBR",
            logging_function,
            nullptr
        );
        env_initialized_ = true;
        Msg("[ONNXModelRunner] ONNX Runtime environment initialized with custom logger");
        return true;
    }
    catch (const Ort::Exception& e) {
        Msg("! [ONNXModelRunner] Failed to initialize ONNX Runtime: %s", e.what());
        return false;
    }
}

void ONNXModelRunner::ShutdownEnvironment() {
    if (env_initialized_) {
        env_.reset();
        env_initialized_ = false;
        Msg("[ONNXModelRunner] ONNX Runtime environment shut down");
    }
}

ONNXModelRunner::~ONNXModelRunner() {
    session_.reset();
    memory_info_.reset();
}

ONNXModelRunner::ONNXModelRunner(ONNXModelRunner&& other) noexcept
    : session_(std::move(other.session_))
    , memory_info_(std::move(other.memory_info_))
    , model_path_(std::move(other.model_path_))
    , use_gpu_(other.use_gpu_)
    , input_names_(std::move(other.input_names_))
    , output_names_(std::move(other.output_names_))
{
}

ONNXModelRunner& ONNXModelRunner::operator=(ONNXModelRunner&& other) noexcept {
    if (this != &other) {
        session_ = std::move(other.session_);
        memory_info_ = std::move(other.memory_info_);
        model_path_ = std::move(other.model_path_);
        use_gpu_ = other.use_gpu_;
        input_names_ = std::move(other.input_names_);
        output_names_ = std::move(other.output_names_);
    }
    return *this;
}

bool ONNXModelRunner::LoadModel(const char* model_path, bool use_gpu, const char* trt_cache_path,
                                const char* trt_profile_min, const char* trt_profile_max, const char* trt_profile_opt) {
    if (!env_initialized_) {
        Msg("! [ONNXModelRunner] Environment not initialized. Call InitializeEnvironment() first.");
        return false;
    }

    if (!FS.exist(model_path, FSType::External)) {
        Msg("! [ONNXModelRunner] Model file not found: %s", model_path);
        return false;
    }

    Ort::SessionOptions session_options;
    session_options.SetIntraOpNumThreads(std::thread::hardware_concurrency());
    session_options.SetGraphOptimizationLevel(GraphOptimizationLevel::ORT_ENABLE_ALL);
    session_options.SetLogSeverityLevel(1);
    session_options.SetExecutionMode(ExecutionMode::ORT_PARALLEL);

    use_gpu_ = false;
    if (use_gpu) {
#ifdef XR_PLATFORM_APPLE
        bool shapes_pinned = false;
        if (trt_profile_opt && trt_profile_opt[0]) {
            u32 c = 0, h = 0, w = 0;
            const char* dims = strchr(trt_profile_opt, ':');
            if (dims && sscanf(dims + 1, "1x%ux%ux%u", &c, &h, &w) == 3) {
                session_options.AddFreeDimensionOverrideByName("batch", 1);
                session_options.AddFreeDimensionOverrideByName("height", h);
                session_options.AddFreeDimensionOverrideByName("width", w);
                shapes_pinned = true;
            }

            const char* comma = strchr(trt_profile_opt, ',');
            const char* feat_dims = comma ? strchr(comma, ':') : nullptr;
            u32 fh = 0, fw = 0;
            if (feat_dims && sscanf(feat_dims + 1, "1x512x%ux%u", &fh, &fw) == 2) {
                session_options.AddFreeDimensionOverrideByName("feat_height", fh);
                session_options.AddFreeDimensionOverrideByName("feat_width", fw);
            }
        }

        try {
            std::unordered_map<std::string, std::string> coreml_opts;
            coreml_opts["ModelFormat"] = "MLProgram";
            coreml_opts["MLComputeUnits"] = "ALL";
            coreml_opts["RequireStaticInputShapes"] = "1";
            if (trt_cache_path && trt_cache_path[0]) {
                coreml_opts["ModelCacheDirectory"] = trt_cache_path;
            }
            session_options.AppendExecutionProvider("CoreML", coreml_opts);
            Msg("[ONNXModelRunner] CoreML acceleration enabled (GPU/ANE, shapes %s)",
                shapes_pinned ? "pinned" : "dynamic - CPU fallback for dynamic subgraphs");
            use_gpu_ = true;
        }
        catch (const Ort::Exception& e) {
            Msg("! [ONNXModelRunner] CoreML provider unavailable, falling back to CPU: %s", e.what());
        }
#else
        Ort::TensorRTProviderOptions trt_options{};

        std::unordered_map<std::string, std::string> trt_opts;

        trt_opts["device_id"] = "0";
        trt_opts["trt_max_workspace_size"] = "2147483648";
        trt_opts["trt_fp16_enable"] = "1";

        if (trt_profile_min && trt_profile_min[0]) trt_opts["trt_profile_min_shapes"] = trt_profile_min;
        if (trt_profile_max && trt_profile_max[0]) trt_opts["trt_profile_max_shapes"] = trt_profile_max;
        if (trt_profile_opt && trt_profile_opt[0]) trt_opts["trt_profile_opt_shapes"] = trt_profile_opt;

        trt_opts["trt_engine_cache_enable"] = "1";
        if (trt_cache_path && trt_cache_path[0] != '\0') {
            trt_opts["trt_engine_cache_path"] = trt_cache_path;
        }

        trt_opts["trt_builder_optimization_level"] = "0";

        trt_opts["trt_build_heuristics_enable"] = "1";

        trt_opts["trt_timing_cache_enable"] = "1";
        if (trt_cache_path && trt_cache_path[0] != '\0') {
            std::string cache_str(trt_cache_path);
            auto last_sep = cache_str.find_last_of("\\/");
            std::string timing_path = (last_sep != std::string::npos) ? cache_str.substr(0, last_sep) : cache_str;
            trt_opts["trt_timing_cache_path"] = timing_path;
        }

        trt_options.Update(trt_opts);
        session_options.AppendExecutionProvider_TensorRT_V2(*trt_options);
        Msg("[ONNXModelRunner] TensorRT V2 GPU acceleration enabled (FP16, profile shapes constrained)");
        use_gpu_ = true;
#endif
    }

    auto create_session = [&](Ort::SessionOptions& options) {
#ifdef XR_PLATFORM_WINDOWS
        std::string str_path(model_path);
        std::wstring wide_path(str_path.begin(), str_path.end());
        session_ = std::make_unique<Ort::Session>(*env_, wide_path.c_str(), options);
#else
        session_ = std::make_unique<Ort::Session>(*env_, model_path, options);
#endif
    };

    try {
        create_session(session_options);
    }
    catch (const Ort::Exception& e) {
        if (!use_gpu_) {
            Msg("! [ONNXModelRunner] Session creation failed: %s", e.what());
            return false;
        }

        Msg("! [ONNXModelRunner] GPU session creation failed, retrying CPU-only: %s", e.what());
        use_gpu_ = false;

        Ort::SessionOptions cpu_options;
        cpu_options.SetIntraOpNumThreads(std::thread::hardware_concurrency());
        cpu_options.SetGraphOptimizationLevel(GraphOptimizationLevel::ORT_ENABLE_ALL);
        cpu_options.SetLogSeverityLevel(1);
        cpu_options.SetExecutionMode(ExecutionMode::ORT_PARALLEL);

        try {
            create_session(cpu_options);
        }
        catch (const Ort::Exception& e2) {
            Msg("! [ONNXModelRunner] CPU session creation failed: %s", e2.what());
            return false;
        }
    }

    memory_info_ = std::make_unique<Ort::MemoryInfo>(
        Ort::MemoryInfo::CreateCpu(OrtArenaAllocator, OrtMemTypeDefault)
    );

    Ort::AllocatorWithDefaultOptions allocator;

    const size_t num_inputs = session_->GetInputCount();
    input_names_.reserve(num_inputs);
    for (size_t i = 0; i < num_inputs; ++i) {
        auto name_ptr = session_->GetInputNameAllocated(i, allocator);
        input_names_.emplace_back(name_ptr.get());
    }

    const size_t num_outputs = session_->GetOutputCount();
    output_names_.reserve(num_outputs);
    for (size_t i = 0; i < num_outputs; ++i) {
        auto name_ptr = session_->GetOutputNameAllocated(i, allocator);
        output_names_.emplace_back(name_ptr.get());
    }

    model_path_ = model_path;

    Msg("[ONNXModelRunner] Loaded model: %s (%zu inputs, %zu outputs)",
        model_path, num_inputs, num_outputs);

    return true;
}

bool ONNXModelRunner::IsLoaded() const {
    return session_ != nullptr;
}

xr_vector<xr_string> ONNXModelRunner::GetInputNames() const {
    return input_names_;
}

xr_vector<xr_string> ONNXModelRunner::GetOutputNames() const {
    return output_names_;
}

Ort::Value ONNXModelRunner::TensorToOrtValue(const Tensor& tensor) {
    return Ort::Value::CreateTensor<float>(
        *memory_info_,
        const_cast<float*>(tensor.data.data()),
        tensor.data.size(),
        tensor.shape.data(),
        tensor.shape.size()
    );
}

Tensor ONNXModelRunner::OrtValueToTensor(Ort::Value& ort_value) {
    Tensor tensor;

    const auto type_info = ort_value.GetTensorTypeAndShapeInfo();
    tensor.shape = type_info.GetShape();

    const float* data_ptr = ort_value.GetTensorData<float>();
    const size_t data_size = std::accumulate(
        tensor.shape.begin(),
        tensor.shape.end(),
        1LL,
        std::multiplies<int64_t>()
    );
    tensor.data.assign(data_ptr, data_ptr + data_size);

    return tensor;
}

Tensor ONNXModelRunner::Run(const Tensor& input) {
    if (!IsLoaded()) {
        Msg("! [ONNXModelRunner] Model not loaded");
        return Tensor{};
    }

    try {
        auto input_tensor = TensorToOrtValue(input);

        std::vector<const char*> input_names_cstr = { input_names_[0].c_str() };
        std::vector<const char*> output_names_cstr = { output_names_[0].c_str() };

        auto output_tensors = session_->Run(
            Ort::RunOptions{nullptr},
            input_names_cstr.data(),
            &input_tensor,
            1,
            output_names_cstr.data(),
            1
        );

        return OrtValueToTensor(output_tensors[0]);
    }
    catch (const Ort::Exception& e) {
        Msg("! [ONNXModelRunner] Inference failed: %s", e.what());
        return Tensor{};
    }
}

xr_vector<Tensor> ONNXModelRunner::Run(
    const xr_vector<Tensor>& inputs,
    const xr_vector<const char*>& input_names,
    const xr_vector<const char*>& output_names)
{
    if (!IsLoaded()) {
        Msg("! [ONNXModelRunner] Model not loaded");
        return {};
    }

    try {
        xr_vector<Ort::Value> input_tensors;
        input_tensors.reserve(inputs.size());
        for (const auto& tensor : inputs) {
            input_tensors.emplace_back(TensorToOrtValue(tensor));
        }

        auto output_tensors = session_->Run(
            Ort::RunOptions{nullptr},
            input_names.data(),
            input_tensors.data(),
            inputs.size(),
            output_names.data(),
            output_names.size()
        );

        xr_vector<Tensor> results;
        results.reserve(output_tensors.size());
        for (auto& ort_tensor : output_tensors) {
            results.emplace_back(OrtValueToTensor(ort_tensor));
        }

        return results;
    }
    catch (const Ort::Exception& e) {
        Msg("! [ONNXModelRunner] Inference failed: %s", e.what());
        return {};
    }
}

void PreprocessingUtils::NormalizeImageNetStandard(Tensor& tensor) {
    constexpr float MEAN[] = {0.5f, 0.5f, 0.5f};
    constexpr float STD[] = {0.5f, 0.5f, 0.5f};

    const u32 H = tensor.height();
    const u32 W = tensor.width();

    const u32 channels_to_normalize = std::min(tensor.channels(), 3u);

    for (u32 c = 0; c < channels_to_normalize; ++c) {
        for (u32 h = 0; h < H; ++h) {
            for (u32 w = 0; w < W; ++w) {
                const u32 idx = c * H * W + h * W + w;
                tensor.data[idx] = (tensor.data[idx] - MEAN[c]) / STD[c];
            }
        }
    }
}

void PreprocessingUtils::NormalizeImageNetDefault(Tensor& tensor) {
    constexpr float MEAN[] = {0.485f, 0.456f, 0.406f};
    constexpr float STD[] = {0.229f, 0.224f, 0.225f};

    const u32 H = tensor.height();
    const u32 W = tensor.width();

    const u32 channels_to_normalize = std::min(tensor.channels(), 3u);

    for (u32 c = 0; c < channels_to_normalize; ++c) {
        for (u32 h = 0; h < H; ++h) {
            for (u32 w = 0; w < W; ++w) {
                const u32 idx = c * H * W + h * W + w;
                tensor.data[idx] = (tensor.data[idx] - MEAN[c]) / STD[c];
            }
        }
    }
}

void PreprocessingUtils::NormalizeImageNet(Tensor& tensor) {
    NormalizeImageNetDefault(tensor);
}

Tensor PreprocessingUtils::ComputeMeanCurvature(const Tensor& normal_map) {
    const u32 H = normal_map.height();
    const u32 W = normal_map.width();

    Tensor blurred = Tensor::Create(1, 3, H, W);
    for (u32 c = 0; c < 3; ++c) {
        for (u32 h = 1; h < H - 1; ++h) {
            for (u32 w = 1; w < W - 1; ++w) {
                float neighbors[9];
                int idx = 0;
                for (int dy = -1; dy <= 1; ++dy) {
                    for (int dx = -1; dx <= 1; ++dx) {
                        neighbors[idx++] = normal_map.data[c * H * W + (h + dy) * W + (w + dx)];
                    }
                }
                std::nth_element(neighbors, neighbors + 4, neighbors + 9);
                blurred.data[c * H * W + h * W + w] = neighbors[4];
            }
        }
    }

    Tensor curvature = Tensor::Create(1, 1, H, W);

    constexpr float sobel_x[9] = {
        -1.0f, 0.0f, 1.0f,
        -2.0f, 0.0f, 2.0f,
        -1.0f, 0.0f, 1.0f
    };
    constexpr float sobel_y[9] = {
        -1.0f, -2.0f, -1.0f,
         0.0f,  0.0f,  0.0f,
         1.0f,  2.0f,  1.0f
    };

    for (u32 h = 1; h < H - 1; ++h) {
        for (u32 w = 1; w < W - 1; ++w) {
            float dnx_dx = 0.0f;
            for (int dy = -1; dy <= 1; ++dy) {
                for (int dx = -1; dx <= 1; ++dx) {
                    const u32 idx = 0 * H * W + (h + dy) * W + (w + dx);
                    dnx_dx += blurred.data[idx] * sobel_x[(dy + 1) * 3 + (dx + 1)];
                }
            }

            float dny_dy = 0.0f;
            for (int dy = -1; dy <= 1; ++dy) {
                for (int dx = -1; dx <= 1; ++dx) {
                    const u32 idx = 1 * H * W + (h + dy) * W + (w + dx);
                    dny_dy += blurred.data[idx] * sobel_y[(dy + 1) * 3 + (dx + 1)];
                }
            }

            curvature.data[h * W + w] = std::abs(0.5f * (dnx_dx + dny_dy));
        }
    }

    std::vector<float> sorted_values = curvature.data;
    std::sort(sorted_values.begin(), sorted_values.end());
    const size_t p99_idx = static_cast<size_t>(sorted_values.size() * 0.99f);
    const float p99 = std::max(sorted_values[p99_idx], 1e-6f);

    for (auto& val : curvature.data) {
        val = std::clamp(val / p99, 0.0f, 1.0f);
    }

    for (auto& val : curvature.data) {
        val = (val - 0.5f) * 2.0f;
    }

    return curvature;
}

namespace {

using Cpx = std::complex<double>;
constexpr double kPi = 3.14159265358979323846;

static void FFTRadix2(std::vector<Cpx>& a, bool inverse) {
    const size_t n = a.size();
    for (size_t i = 1, j = 0; i < n; ++i) {
        size_t bit = n >> 1;
        for (; j & bit; bit >>= 1) j ^= bit;
        j ^= bit;
        if (i < j) std::swap(a[i], a[j]);
    }
    for (size_t len = 2; len <= n; len <<= 1) {
        const double ang = 2.0 * kPi / static_cast<double>(len) * (inverse ? 1.0 : -1.0);
        const Cpx wlen(std::cos(ang), std::sin(ang));
        for (size_t i = 0; i < n; i += len) {
            Cpx w(1.0, 0.0);
            const size_t half = len >> 1;
            for (size_t j = 0; j < half; ++j) {
                const Cpx u = a[i + j];
                const Cpx v = a[i + j + half] * w;
                a[i + j] = u + v;
                a[i + j + half] = u - v;
                w *= wlen;
            }
        }
    }
    if (inverse) {
        const double invN = 1.0 / static_cast<double>(n);
        for (auto& x : a) x *= invN;
    }
}

static void FFT1D(std::vector<Cpx>& a, bool inverse) {
    const size_t n = a.size();
    if (n <= 1) return;
    if ((n & (n - 1)) == 0) {
        FFTRadix2(a, inverse);
        return;
    }
    size_t m = 1;
    while (m < 2 * n - 1) m <<= 1;
    std::vector<Cpx> chirp(n), fa(m, Cpx(0.0, 0.0)), fb(m, Cpx(0.0, 0.0));
    const double sign = inverse ? 1.0 : -1.0;
    for (size_t k = 0; k < n; ++k) {
        const double angle = sign * kPi * static_cast<double>((k * k) % (2 * n)) / static_cast<double>(n);
        chirp[k] = Cpx(std::cos(angle), std::sin(angle));
        fa[k] = a[k] * chirp[k];
        fb[k] = std::conj(chirp[k]);
        if (k > 0) fb[m - k] = std::conj(chirp[k]);
    }
    FFTRadix2(fa, false);
    FFTRadix2(fb, false);
    for (size_t k = 0; k < m; ++k) fa[k] *= fb[k];
    FFTRadix2(fa, true);
    const double scale = inverse ? (1.0 / static_cast<double>(n)) : 1.0;
    for (size_t k = 0; k < n; ++k) a[k] = fa[k] * chirp[k] * scale;
}

static void FFT2D(std::vector<Cpx>& grid, size_t H, size_t W, bool inverse) {
    std::vector<Cpx> buf(std::max(H, W));
    buf.resize(W);
    for (size_t y = 0; y < H; ++y) {
        std::copy(grid.begin() + y * W, grid.begin() + (y + 1) * W, buf.begin());
        FFT1D(buf, inverse);
        std::copy(buf.begin(), buf.end(), grid.begin() + y * W);
    }
    buf.resize(H);
    for (size_t x = 0; x < W; ++x) {
        for (size_t y = 0; y < H; ++y) buf[y] = grid[y * W + x];
        FFT1D(buf, inverse);
        for (size_t y = 0; y < H; ++y) grid[y * W + x] = buf[y];
    }
}

} // namespace

Tensor PreprocessingUtils::ComputePoissonCoarse(const Tensor& normal_map) {
    const u32 H = normal_map.height();
    const u32 W = normal_map.width();
    const u32 HW = H * W;

    Tensor blurred = Tensor::Create(1, 3, H, W);
    for (u32 c = 0; c < 3; ++c) {
        const u32 cOff = c * HW;
        for (u32 h = 0; h < H; ++h) {
            for (u32 w = 0; w < W; ++w) {
                float neighbors[9];
                int idx = 0;
                for (int dy = -1; dy <= 1; ++dy) {
                    const u32 yy = static_cast<u32>(std::clamp(static_cast<int>(h) + dy, 0, static_cast<int>(H) - 1));
                    for (int dx = -1; dx <= 1; ++dx) {
                        const u32 xx = static_cast<u32>(std::clamp(static_cast<int>(w) + dx, 0, static_cast<int>(W) - 1));
                        neighbors[idx++] = normal_map.data[cOff + yy * W + xx];
                    }
                }
                std::nth_element(neighbors, neighbors + 4, neighbors + 9);
                blurred.data[cOff + h * W + w] = neighbors[4];
            }
        }
    }

    const size_t pH = static_cast<size_t>(H) * 2;
    const size_t pW = static_cast<size_t>(W) * 2;
    std::vector<Cpx> gx_pad(pH * pW, Cpx(0.0, 0.0));
    std::vector<Cpx> gy_pad(pH * pW, Cpx(0.0, 0.0));

    for (u32 y = 0; y < H; ++y) {
        const size_t yr = pH - 1 - y;
        for (u32 x = 0; x < W; ++x) {
            const u32 idx = y * W + x;
            const float nx = blurred.data[0 * HW + idx];
            const float ny = blurred.data[1 * HW + idx];
            const float nz = std::clamp(blurred.data[2 * HW + idx], 1e-3f, 1.0f);
            const double gx = std::clamp(static_cast<double>(nx / nz), -10.0, 10.0);
            const double gy = std::clamp(static_cast<double>(ny / nz), -10.0, 10.0);
            const size_t xr = pW - 1 - x;

            gx_pad[y  * pW + x ] = Cpx( gx, 0.0);
            gx_pad[y  * pW + xr] = Cpx(-gx, 0.0);
            gx_pad[yr * pW + x ] = Cpx( gx, 0.0);
            gx_pad[yr * pW + xr] = Cpx(-gx, 0.0);

            gy_pad[y  * pW + x ] = Cpx( gy, 0.0);
            gy_pad[y  * pW + xr] = Cpx( gy, 0.0);
            gy_pad[yr * pW + x ] = Cpx(-gy, 0.0);
            gy_pad[yr * pW + xr] = Cpx(-gy, 0.0);
        }
    }

    FFT2D(gx_pad, pH, pW, false);
    FFT2D(gy_pad, pH, pW, false);

    std::vector<Cpx> H_freq(pH * pW, Cpx(0.0, 0.0));
    const double twoPi = 2.0 * kPi;
    for (size_t fy_i = 0; fy_i < pH; ++fy_i) {
        const double fy = (fy_i <= pH / 2)
            ? static_cast<double>(fy_i) / static_cast<double>(pH)
            : static_cast<double>(static_cast<ptrdiff_t>(fy_i) - static_cast<ptrdiff_t>(pH)) / static_cast<double>(pH);
        const double wy = twoPi * fy;
        for (size_t fx_i = 0; fx_i < pW; ++fx_i) {
            if (fy_i == 0 && fx_i == 0) continue;
            const double fx = (fx_i <= pW / 2)
                ? static_cast<double>(fx_i) / static_cast<double>(pW)
                : static_cast<double>(static_cast<ptrdiff_t>(fx_i) - static_cast<ptrdiff_t>(pW)) / static_cast<double>(pW);
            const double wx = twoPi * fx;
            const double denom = wx * wx + wy * wy;
            const size_t k = fy_i * pW + fx_i;
            const Cpx div = Cpx(0.0, wx) * gx_pad[k] + Cpx(0.0, wy) * gy_pad[k];
            H_freq[k] = div / denom;
        }
    }

    FFT2D(H_freq, pH, pW, true);

    Tensor height = Tensor::Create(1, 1, H, W);
    for (u32 y = 0; y < H; ++y) {
        for (u32 x = 0; x < W; ++x) {
            height.data[y * W + x] = static_cast<float>(H_freq[y * pW + x].real());
        }
    }

    const float min_h = *std::min_element(height.data.begin(), height.data.end());
    const float max_h = *std::max_element(height.data.begin(), height.data.end());
    const float range_h = max_h - min_h + 1e-6f;
    for (auto& val : height.data) {
        val = (val - min_h) / range_h;
    }

    std::vector<float> sorted_values = height.data;
    std::sort(sorted_values.begin(), sorted_values.end());
    const size_t p1_idx = static_cast<size_t>(sorted_values.size() * 0.01);
    const size_t p99_idx = std::min(sorted_values.size() - 1, static_cast<size_t>(sorted_values.size() * 0.99));
    const float p1 = sorted_values[p1_idx];
    const float p99 = sorted_values[p99_idx];

    for (auto& val : height.data) {
        val = (std::clamp(val, p1, p99) - p1) / (p99 - p1 + 1e-6f);
    }

    constexpr int kRadius = 7;
    constexpr float kSigma = 5.0f;
    float k1d[15];
    float kSum = 0.0f;
    for (int i = -kRadius; i <= kRadius; ++i) {
        k1d[i + kRadius] = std::exp(-static_cast<float>(i * i) / (2.0f * kSigma * kSigma));
        kSum += k1d[i + kRadius];
    }
    for (int i = 0; i < 15; ++i) k1d[i] /= kSum;

    Tensor tmp = Tensor::Create(1, 1, H, W);
    for (u32 y = 0; y < H; ++y) {
        for (u32 x = 0; x < W; ++x) {
            float acc = 0.0f;
            for (int k = -kRadius; k <= kRadius; ++k) {
                const u32 xx = static_cast<u32>(std::clamp(static_cast<int>(x) + k, 0, static_cast<int>(W) - 1));
                acc += height.data[y * W + xx] * k1d[k + kRadius];
            }
            tmp.data[y * W + x] = acc;
        }
    }

    Tensor blurred_height = Tensor::Create(1, 1, H, W);
    for (u32 y = 0; y < H; ++y) {
        for (u32 x = 0; x < W; ++x) {
            float acc = 0.0f;
            for (int k = -kRadius; k <= kRadius; ++k) {
                const u32 yy = static_cast<u32>(std::clamp(static_cast<int>(y) + k, 0, static_cast<int>(H) - 1));
                acc += tmp.data[yy * W + x] * k1d[k + kRadius];
            }
            blurred_height.data[y * W + x] = (acc - 0.5f) * 2.0f;
        }
    }

    return blurred_height;
}

Tensor PreprocessingUtils::LogitsToMask(const Tensor& logits, u32 num_classes) {
    const u32 H = logits.height();
    const u32 W = logits.width();

    Tensor mask = Tensor::Create(1, num_classes, H, W);

    for (u32 h = 0; h < H; ++h) {
        for (u32 w = 0; w < W; ++w) {
            float max_logit = -std::numeric_limits<float>::infinity();
            for (u32 c = 0; c < num_classes; ++c) {
                const u32 idx = c * H * W + h * W + w;
                max_logit = std::max(max_logit, logits.data[idx]);
            }

            float sum_exp = 0.0f;
            for (u32 c = 0; c < num_classes; ++c) {
                const u32 idx = c * H * W + h * W + w;
                sum_exp += std::exp(logits.data[idx] - max_logit);
            }

            for (u32 c = 0; c < num_classes; ++c) {
                const u32 idx = c * H * W + h * W + w;
                mask.data[idx] = std::exp(logits.data[idx] - max_logit) / sum_exp;
            }
        }
    }

    return mask;
}

Tensor PreprocessingUtils::Upsample(const Tensor& input, u32 target_height, u32 target_width) {
    const u32 C = input.channels();
    const u32 src_H = input.height();
    const u32 src_W = input.width();

    Tensor output = Tensor::Create(1, C, target_height, target_width);

    const float scale_h = static_cast<float>(src_H) / static_cast<float>(target_height);
    const float scale_w = static_cast<float>(src_W) / static_cast<float>(target_width);

    for (u32 c = 0; c < C; ++c) {
        for (u32 h = 0; h < target_height; ++h) {
            for (u32 w = 0; w < target_width; ++w) {
                const float src_h = h * scale_h;
                const float src_w = w * scale_w;

                const u32 h0 = static_cast<u32>(src_h);
                const u32 w0 = static_cast<u32>(src_w);
                const u32 h1 = std::min(h0 + 1, src_H - 1);
                const u32 w1 = std::min(w0 + 1, src_W - 1);

                const float dh = src_h - h0;
                const float dw = src_w - w0;

                const u32 idx00 = c * src_H * src_W + h0 * src_W + w0;
                const u32 idx01 = c * src_H * src_W + h0 * src_W + w1;
                const u32 idx10 = c * src_H * src_W + h1 * src_W + w0;
                const u32 idx11 = c * src_H * src_W + h1 * src_W + w1;

                const float v00 = input.data[idx00];
                const float v01 = input.data[idx01];
                const float v10 = input.data[idx10];
                const float v11 = input.data[idx11];

                const float v0 = v00 * (1.0f - dw) + v01 * dw;
                const float v1 = v10 * (1.0f - dw) + v11 * dw;
                const float v = v0 * (1.0f - dh) + v1 * dh;

                const u32 out_idx = c * target_height * target_width + h * target_width + w;
                output.data[out_idx] = v;
            }
        }
    }

    return output;
}

bool PBRPipeline::Initialize(const PBRPipelineConfig& config) {
    config_ = config;
    unified_v2_mode_ = false;
    pbr_v2_path_.clear();

    Msg("[PBRPipeline] Initializing AI models from: $game_data$/%s", config.model_dir.c_str());

    if (!ONNXModelRunner::InitializeEnvironment()) {
        return false;
    }

    string_path cache_path_init;
    FS.update_path(cache_path_init, "$game_data$", (config.model_dir + "\\trt_cache").c_str());
    convert_path_separators(cache_path_init);
    trt_cache_path_ = cache_path_init;

    // Prefer unified single-model pbr_v2 (static 512x512 tiled) when present.
    const char* v2_candidates[] = { "\\pbr_v2_fp16.onnx", "\\pbr_v2.onnx" };
    for (const char* cand : v2_candidates) {
        string_path v2_path;
        FS.update_path(v2_path, "$game_data$", (config.model_dir + cand).c_str());
        convert_path_separators(v2_path);
        if (FS.exist(v2_path, FSType::External)) {
            pbr_v2_path_ = v2_path;
            unified_v2_mode_ = true;
            initialized_ = true;
            Msg("[PBRPipeline] Unified v2 model detected: %s (static 512x512 tiled mode)", v2_path);
            return true;
        }
    }

    string_path seg_path, albedo_path, albedo_uncond_path, parallax_path, ao_path, metallic_path, roughness_path;
    FS.update_path(seg_path, "$game_data$", (config.model_dir + "\\segformer.onnx").c_str());
    FS.update_path(albedo_path, "$game_data$", (config.model_dir + "\\unet_albedo.onnx").c_str());
    FS.update_path(albedo_uncond_path, "$game_data$", (config.model_dir + "\\unet_albedo_uncond.onnx").c_str());
    FS.update_path(parallax_path, "$game_data$", (config.model_dir + "\\unet_parallax.onnx").c_str());
    FS.update_path(ao_path, "$game_data$", (config.model_dir + "\\unet_ao.onnx").c_str());
    FS.update_path(metallic_path, "$game_data$", (config.model_dir + "\\unet_metallic.onnx").c_str());
    FS.update_path(roughness_path, "$game_data$", (config.model_dir + "\\unet_roughness.onnx").c_str());

    char* const model_paths[] = { seg_path, albedo_path, albedo_uncond_path, parallax_path, ao_path, metallic_path, roughness_path };
    for (char* p : model_paths)
        convert_path_separators(p);

    bool all_exist = true;
    all_exist &= FS.exist(seg_path, FSType::External);
    all_exist &= FS.exist(albedo_path, FSType::External);
    all_exist &= FS.exist(albedo_uncond_path, FSType::External);
    all_exist &= FS.exist(parallax_path, FSType::External);
    all_exist &= FS.exist(ao_path, FSType::External);
    all_exist &= FS.exist(metallic_path, FSType::External);
    all_exist &= FS.exist(roughness_path, FSType::External);

    if (!all_exist) {
        Msg("! [PBRPipeline] One or more model files not found");
        return false;
    }

    segformer_path_ = seg_path;
    unet_albedo_path_ = albedo_path;
    unet_albedo_uncond_path_ = albedo_uncond_path;
    unet_parallax_path_ = parallax_path;
    unet_ao_path_ = ao_path;
    unet_metallic_path_ = metallic_path;
    unet_roughness_path_ = roughness_path;

    string_path cache_path;
    FS.update_path(cache_path, "$game_data$", (config.model_dir + "\\trt_cache").c_str());
    convert_path_separators(cache_path);
    trt_cache_path_ = cache_path;
    Msg("[PBRPipeline] TensorRT cache path: %s", trt_cache_path_.c_str());

    initialized_ = true;
    Msg("[PBRPipeline] All model paths validated (models loaded on-demand)");
    return true;
}

static std::string TRT_ProfileSingle(const char* input_name, u32 channels, u32 H, u32 W) {
    char buf[128];
    xr_sprintf(buf, sizeof(buf), "%s:1x%ux%ux%u", input_name, channels, H, W);
    return buf;
}

static constexpr u32 MATERIAL_CLASS_COUNT = 10;
static constexpr u32 STAGE2_MR_INPUT_CH = 6 + MATERIAL_CLASS_COUNT;

static std::string TRT_ProfileWithFeatures(const char* input_name, u32 channels, u32 H, u32 W) {
    u32 fH = std::max(H / 32, 1u);
    u32 fW = std::max(W / 32, 1u);
    char buf[256];
    xr_sprintf(buf, sizeof(buf), "%s:1x%ux%ux%u,seg_features:1x512x%ux%u",
        input_name, channels, H, W, fH, fW);
    return buf;
}

static void FormatResCachePath(char* buf, size_t bufSize, const char* trt_cache_path, u32 W, u32 H) {
    xr_sprintf(buf, bufSize, "%s\\%ux%u", trt_cache_path, W, H);
    convert_path_separators(buf);
    std::filesystem::create_directories(buf);
}

void PBRPipeline::ResetAllCachedModels() {
    cached_unet_albedo_uncond_ = ONNXModelRunner();
    cached_segformer_ = ONNXModelRunner();
    cached_unet_albedo_ = ONNXModelRunner();
    cached_unet_parallax_ = ONNXModelRunner();
    cached_unet_ao_ = ONNXModelRunner();
    cached_unet_metallic_ = ONNXModelRunner();
    cached_unet_roughness_ = ONNXModelRunner();
    loaded_stage_ = LoadedStage::None;
    cached_H_ = 0;
    cached_W_ = 0;
}

bool PBRPipeline::EnsureStage1ModelsLoaded(u32 H, u32 W) {
    if (cached_H_ == H && cached_W_ == W &&
        (loaded_stage_ == LoadedStage::Stage1 || loaded_stage_ == LoadedStage::All) &&
        cached_unet_albedo_uncond_.IsLoaded() && cached_segformer_.IsLoaded() &&
        cached_unet_albedo_.IsLoaded()) {
        return true;
    }

    Msg("[PBRPipeline] Loading Stage1 models for %ux%u", W, H);

    auto prof_uncond = TRT_ProfileSingle("image", 6, H, W);
    auto prof_seg = TRT_ProfileSingle("input", 6, H, W);
    auto prof_albedo = TRT_ProfileWithFeatures("image", 6, H, W);

    char res_cache[512];
    FormatResCachePath(res_cache, sizeof(res_cache), trt_cache_path_.c_str(), W, H);
    ResetAllCachedModels();

    bool ok = true;
    ok = ok && cached_unet_albedo_uncond_.LoadModel(unet_albedo_uncond_path_.c_str(), config_.use_gpu, res_cache,
            prof_uncond.c_str(), prof_uncond.c_str(), prof_uncond.c_str());
    ok = ok && cached_segformer_.LoadModel(segformer_path_.c_str(), config_.use_gpu, res_cache,
            prof_seg.c_str(), prof_seg.c_str(), prof_seg.c_str());
    ok = ok && cached_unet_albedo_.LoadModel(unet_albedo_path_.c_str(), config_.use_gpu, res_cache,
            prof_albedo.c_str(), prof_albedo.c_str(), prof_albedo.c_str());

    if (ok) {
        cached_H_ = H;
        cached_W_ = W;
        loaded_stage_ = LoadedStage::Stage1;
    } else {
        Msg("! [PBRPipeline] Failed to load Stage1 models for %ux%u", W, H);
        ResetAllCachedModels();
    }

    return ok;
}

bool PBRPipeline::EnsureStage2ModelsLoaded(u32 H, u32 W) {
    if (cached_H_ == H && cached_W_ == W &&
        (loaded_stage_ == LoadedStage::Stage2 || loaded_stage_ == LoadedStage::All) &&
        cached_unet_parallax_.IsLoaded() && cached_unet_ao_.IsLoaded() &&
        cached_unet_metallic_.IsLoaded() && cached_unet_roughness_.IsLoaded()) {
        return true;
    }

    Msg("[PBRPipeline] Loading Stage2 models for %ux%u", W, H);

    auto prof_5ch = TRT_ProfileWithFeatures("image", 5, H, W);
    auto prof_12ch = TRT_ProfileWithFeatures("image", STAGE2_MR_INPUT_CH, H, W);

    char res_cache[512];
    FormatResCachePath(res_cache, sizeof(res_cache), trt_cache_path_.c_str(), W, H);
    ResetAllCachedModels();

    bool ok = true;
    ok = ok && cached_unet_parallax_.LoadModel(unet_parallax_path_.c_str(), config_.use_gpu, res_cache,
            prof_5ch.c_str(), prof_5ch.c_str(), prof_5ch.c_str());
    ok = ok && cached_unet_ao_.LoadModel(unet_ao_path_.c_str(), config_.use_gpu, res_cache,
            prof_5ch.c_str(), prof_5ch.c_str(), prof_5ch.c_str());
    ok = ok && cached_unet_metallic_.LoadModel(unet_metallic_path_.c_str(), config_.use_gpu, res_cache,
            prof_12ch.c_str(), prof_12ch.c_str(), prof_12ch.c_str());
    ok = ok && cached_unet_roughness_.LoadModel(unet_roughness_path_.c_str(), config_.use_gpu, res_cache,
            prof_12ch.c_str(), prof_12ch.c_str(), prof_12ch.c_str());

    if (ok) {
        cached_H_ = H;
        cached_W_ = W;
        loaded_stage_ = LoadedStage::Stage2;
    } else {
        Msg("! [PBRPipeline] Failed to load Stage2 models for %ux%u", W, H);
        ResetAllCachedModels();
    }

    return ok;
}

bool PBRPipeline::EnsureAllModelsLoaded(u32 H, u32 W) {
    if (cached_H_ == H && cached_W_ == W && loaded_stage_ == LoadedStage::All &&
        cached_unet_albedo_uncond_.IsLoaded() && cached_segformer_.IsLoaded() &&
        cached_unet_albedo_.IsLoaded() && cached_unet_parallax_.IsLoaded() &&
        cached_unet_ao_.IsLoaded() && cached_unet_metallic_.IsLoaded() &&
        cached_unet_roughness_.IsLoaded()) {
        return true;
    }

    Msg("[PBRPipeline] Loading all models for %ux%u", W, H);

    auto prof_uncond = TRT_ProfileSingle("image", 6, H, W);
    auto prof_seg = TRT_ProfileSingle("input", 6, H, W);
    auto prof_albedo = TRT_ProfileWithFeatures("image", 6, H, W);
    auto prof_5ch = TRT_ProfileWithFeatures("image", 5, H, W);
    auto prof_12ch = TRT_ProfileWithFeatures("image", STAGE2_MR_INPUT_CH, H, W);

    char res_cache[512];
    FormatResCachePath(res_cache, sizeof(res_cache), trt_cache_path_.c_str(), W, H);
    ResetAllCachedModels();

    bool ok = true;
    ok = ok && cached_unet_albedo_uncond_.LoadModel(unet_albedo_uncond_path_.c_str(), config_.use_gpu, res_cache,
            prof_uncond.c_str(), prof_uncond.c_str(), prof_uncond.c_str());
    ok = ok && cached_segformer_.LoadModel(segformer_path_.c_str(), config_.use_gpu, res_cache,
            prof_seg.c_str(), prof_seg.c_str(), prof_seg.c_str());
    ok = ok && cached_unet_albedo_.LoadModel(unet_albedo_path_.c_str(), config_.use_gpu, res_cache,
            prof_albedo.c_str(), prof_albedo.c_str(), prof_albedo.c_str());
    ok = ok && cached_unet_parallax_.LoadModel(unet_parallax_path_.c_str(), config_.use_gpu, res_cache,
            prof_5ch.c_str(), prof_5ch.c_str(), prof_5ch.c_str());
    ok = ok && cached_unet_ao_.LoadModel(unet_ao_path_.c_str(), config_.use_gpu, res_cache,
            prof_5ch.c_str(), prof_5ch.c_str(), prof_5ch.c_str());
    ok = ok && cached_unet_metallic_.LoadModel(unet_metallic_path_.c_str(), config_.use_gpu, res_cache,
            prof_12ch.c_str(), prof_12ch.c_str(), prof_12ch.c_str());
    ok = ok && cached_unet_roughness_.LoadModel(unet_roughness_path_.c_str(), config_.use_gpu, res_cache,
            prof_12ch.c_str(), prof_12ch.c_str(), prof_12ch.c_str());

    if (ok) {
        cached_H_ = H;
        cached_W_ = W;
        loaded_stage_ = LoadedStage::All;
    } else {
        Msg("! [PBRPipeline] Failed to load models for %ux%u", W, H);
        ResetAllCachedModels();
    }

    return ok;
}

PBRPipeline::Stage1Outputs PBRPipeline::RunStage1(const Tensor& diffuse, const Tensor& normal) {
    Stage1Outputs result;

    const u32 H = diffuse.height();
    const u32 W = diffuse.width();

    if (config_.verbose) {
        Msg("[PBRPipeline] Stage1: Processing %ux%u texture (Two-Pass Albedo)", W, H);
    }

    if (!cached_unet_albedo_uncond_.IsLoaded() || !cached_segformer_.IsLoaded() || !cached_unet_albedo_.IsLoaded()) {
        Msg("! [PBRPipeline] Stage1: Models not loaded for %ux%u", W, H);
        return result;
    }

    Tensor diffuse_std = Tensor::Create(1, 3, H, W);
    Tensor normal_std = Tensor::Create(1, 3, H, W);

    for (u32 c = 0; c < 3; ++c) {
        for (u32 i = 0; i < H * W; ++i) {
            diffuse_std.data[c * H * W + i] = diffuse.data[c * H * W + i];
            normal_std.data[c * H * W + i] = normal.data[c * H * W + i];
        }
    }

    PreprocessingUtils::NormalizeImageNetStandard(diffuse_std);
    PreprocessingUtils::NormalizeImageNetStandard(normal_std);

    Tensor input_6ch_std = Tensor::Create(1, 6, H, W);

    for (u32 c = 0; c < 3; ++c) {
        for (u32 i = 0; i < H * W; ++i) {
            input_6ch_std.data[c * H * W + i] = diffuse_std.data[c * H * W + i];
        }
    }

    for (u32 c = 0; c < 3; ++c) {
        for (u32 i = 0; i < H * W; ++i) {
            input_6ch_std.data[(c + 3) * H * W + i] = normal_std.data[c * H * W + i];
        }
    }

    xr_vector<Tensor> uncond_inputs = { input_6ch_std };
    xr_vector<const char*> uncond_input_names = { "image" };
    xr_vector<const char*> uncond_output_names = { "albedo" };

    xr_vector<Tensor> uncond_outputs = cached_unet_albedo_uncond_.Run(uncond_inputs, uncond_input_names, uncond_output_names);

    if (uncond_outputs.empty()) {
        Msg("! [PBRPipeline] Stage1: UNet Albedo Uncond failed");
        return result;
    }

    Tensor dirty_albedo = std::move(uncond_outputs[0]);

    if (config_.verbose) {
        Msg("[PBRPipeline] First pass (uncond): Dirty albedo [%u,%u,%u,%u]",
            dirty_albedo.batch(), dirty_albedo.channels(),
            dirty_albedo.height(), dirty_albedo.width());
    }

    PreprocessingUtils::NormalizeImageNetDefault(dirty_albedo);

    Tensor segformer_input_6ch = Tensor::Create(1, 6, H, W);

    for (u32 c = 0; c < 3; ++c) {
        for (u32 i = 0; i < H * W; ++i) {
            segformer_input_6ch.data[c * H * W + i] = dirty_albedo.data[c * H * W + i];
        }
    }

    for (u32 c = 0; c < 3; ++c) {
        for (u32 i = 0; i < H * W; ++i) {
            segformer_input_6ch.data[(c + 3) * H * W + i] = normal_std.data[c * H * W + i];
        }
    }

    xr_vector<Tensor> seg_inputs = { segformer_input_6ch };
    xr_vector<const char*> seg_input_names = { "input" };
    xr_vector<const char*> seg_output_names = { "logits", "features" };

    xr_vector<Tensor> seg_outputs = cached_segformer_.Run(seg_inputs, seg_input_names, seg_output_names);

    if (seg_outputs.size() != 2) {
        Msg("! [PBRPipeline] Stage1: SegFormer returned %zu outputs, expected 2", seg_outputs.size());
        return result;
    }

    result.material_logits = std::move(seg_outputs[0]);
    result.seg_features = std::move(seg_outputs[1]);

    if (config_.verbose) {
        Msg("[PBRPipeline] SegFormer output: logits [%u,%u,%u,%u], features [%u,%u,%u,%u]",
            result.material_logits.batch(), result.material_logits.channels(),
            result.material_logits.height(), result.material_logits.width(),
            result.seg_features.batch(), result.seg_features.channels(),
            result.seg_features.height(), result.seg_features.width());
    }

    xr_vector<Tensor> albedo_inputs = { input_6ch_std, result.seg_features };
    xr_vector<const char*> albedo_input_names = { "image", "seg_features" };
    xr_vector<const char*> albedo_output_names = { "albedo" };

    xr_vector<Tensor> albedo_outputs = cached_unet_albedo_.Run(albedo_inputs, albedo_input_names, albedo_output_names);

    if (albedo_outputs.empty()) {
        Msg("! [PBRPipeline] Stage1: UNet Albedo failed");
        return result;
    }

    result.albedo = std::move(albedo_outputs[0]);

    if (config_.verbose) {
        Msg("[PBRPipeline] Second pass (cond): Final albedo [%u,%u,%u,%u]",
            result.albedo.batch(), result.albedo.channels(),
            result.albedo.height(), result.albedo.width());
    }

    result.success = true;
    return result;
}

struct Stage2Inputs {
    Tensor input_5ch;
    Tensor input_12ch;
};

static Stage2Inputs PrepareStage2Inputs(
    const Tensor& albedo, const Tensor& normal,
    const Tensor& material_logits, u32 H, u32 W, bool verbose)
{
    Stage2Inputs result;

    Tensor albedo_std = Tensor::Create(1, 3, H, W);
    Tensor albedo_default = Tensor::Create(1, 3, H, W);
    Tensor normal_std = Tensor::Create(1, 3, H, W);

    for (u32 c = 0; c < 3; ++c) {
        for (u32 i = 0; i < H * W; ++i) {
            albedo_std.data[c * H * W + i] = albedo.data[c * H * W + i];
            albedo_default.data[c * H * W + i] = albedo.data[c * H * W + i];
            normal_std.data[c * H * W + i] = normal.data[c * H * W + i];
        }
    }

    PreprocessingUtils::NormalizeImageNetStandard(albedo_std);
    PreprocessingUtils::NormalizeImageNetDefault(albedo_default);
    PreprocessingUtils::NormalizeImageNetStandard(normal_std);

    Tensor curvature = PreprocessingUtils::ComputeMeanCurvature(normal_std);
    Tensor poisson = PreprocessingUtils::ComputePoissonCoarse(normal_std);

    constexpr u32 NUM_CLASSES = MATERIAL_CLASS_COUNT;
    Tensor material_mask = PreprocessingUtils::LogitsToMask(material_logits, NUM_CLASSES);
    material_mask = PreprocessingUtils::Upsample(material_mask, H, W);

    if (verbose) {
        Msg("[PBRPipeline] Preprocessing: curvature [%u,%u,%u,%u], poisson [%u,%u,%u,%u], mask [%u,%u,%u,%u]",
            curvature.batch(), curvature.channels(), curvature.height(), curvature.width(),
            poisson.batch(), poisson.channels(), poisson.height(), poisson.width(),
            material_mask.batch(), material_mask.channels(), material_mask.height(), material_mask.width());
    }

    result.input_5ch = Tensor::Create(1, 5, H, W);
    for (u32 c = 0; c < 3; ++c) {
        for (u32 i = 0; i < H * W; ++i) {
            result.input_5ch.data[c * H * W + i] = normal_std.data[c * H * W + i];
        }
    }
    for (u32 i = 0; i < H * W; ++i) {
        result.input_5ch.data[3 * H * W + i] = curvature.data[i];
        result.input_5ch.data[4 * H * W + i] = poisson.data[i];
    }

    result.input_12ch = Tensor::Create(1, STAGE2_MR_INPUT_CH, H, W);
    for (u32 c = 0; c < 3; ++c) {
        for (u32 i = 0; i < H * W; ++i) {
            result.input_12ch.data[c * H * W + i] = albedo_default.data[c * H * W + i];
        }
    }
    for (u32 c = 0; c < 3; ++c) {
        for (u32 i = 0; i < H * W; ++i) {
            result.input_12ch.data[(c + 3) * H * W + i] = normal_std.data[c * H * W + i];
        }
    }
    for (u32 c = 0; c < NUM_CLASSES; ++c) {
        for (u32 i = 0; i < H * W; ++i) {
            result.input_12ch.data[(c + 6) * H * W + i] = material_mask.data[c * H * W + i];
        }
    }

    return result;
}

PBRPipeline::Stage2Outputs PBRPipeline::RunStage2(
    const Tensor& albedo,
    const Tensor& normal,
    const Tensor& material_logits,
    const Tensor& seg_features)
{
    Stage2Outputs result;

    const u32 H = normal.height();
    const u32 W = normal.width();

    if (!cached_unet_parallax_.IsLoaded() || !cached_unet_ao_.IsLoaded() ||
        !cached_unet_metallic_.IsLoaded() || !cached_unet_roughness_.IsLoaded()) {
        Msg("! [PBRPipeline] Stage2: Models not loaded for %ux%u", W, H);
        return result;
    }

    const bool sequential = (loaded_stage_ == LoadedStage::Stage2);

    auto prepared = PrepareStage2Inputs(albedo, normal, material_logits, H, W, config_.verbose);

    xr_vector<Tensor> parallax_outputs, ao_outputs, metallic_outputs, roughness_outputs;
    bool parallax_ok = false, ao_ok = false, metallic_ok = false, roughness_ok = false;

    if (sequential) {
        {
            xr_vector<Tensor> inputs = { prepared.input_5ch, seg_features };
            xr_vector<const char*> in_names = { "image", "seg_features" };
            xr_vector<const char*> out_names = { "output" };
            parallax_outputs = cached_unet_parallax_.Run(inputs, in_names, out_names);
            parallax_ok = !parallax_outputs.empty();
        }

        {
            xr_vector<Tensor> inputs = { prepared.input_5ch, seg_features };
            xr_vector<const char*> in_names = { "image", "seg_features" };
            xr_vector<const char*> out_names = { "output" };
            ao_outputs = cached_unet_ao_.Run(inputs, in_names, out_names);
            ao_ok = !ao_outputs.empty();
        }

        {
            xr_vector<Tensor> inputs = { prepared.input_12ch, seg_features };
            xr_vector<const char*> in_names = { "image", "seg_features" };
            xr_vector<const char*> out_names = { "output" };
            metallic_outputs = cached_unet_metallic_.Run(inputs, in_names, out_names);
            metallic_ok = !metallic_outputs.empty();
        }

        {
            xr_vector<Tensor> inputs = { prepared.input_12ch, seg_features };
            xr_vector<const char*> in_names = { "image", "seg_features" };
            xr_vector<const char*> out_names = { "output" };
            roughness_outputs = cached_unet_roughness_.Run(inputs, in_names, out_names);
            roughness_ok = !roughness_outputs.empty();
        }
    } else {
        std::thread ao_thread([&]() {
            xr_vector<Tensor> inputs = { prepared.input_5ch, seg_features };
            xr_vector<const char*> in_names = { "image", "seg_features" };
            xr_vector<const char*> out_names = { "output" };
            ao_outputs = cached_unet_ao_.Run(inputs, in_names, out_names);
            ao_ok = !ao_outputs.empty();
        });

        std::thread metallic_thread([&]() {
            xr_vector<Tensor> inputs = { prepared.input_12ch, seg_features };
            xr_vector<const char*> in_names = { "image", "seg_features" };
            xr_vector<const char*> out_names = { "output" };
            metallic_outputs = cached_unet_metallic_.Run(inputs, in_names, out_names);
            metallic_ok = !metallic_outputs.empty();
        });

        std::thread roughness_thread([&]() {
            xr_vector<Tensor> inputs = { prepared.input_12ch, seg_features };
            xr_vector<const char*> in_names = { "image", "seg_features" };
            xr_vector<const char*> out_names = { "output" };
            roughness_outputs = cached_unet_roughness_.Run(inputs, in_names, out_names);
            roughness_ok = !roughness_outputs.empty();
        });

        {
            xr_vector<Tensor> inputs = { prepared.input_5ch, seg_features };
            xr_vector<const char*> in_names = { "image", "seg_features" };
            xr_vector<const char*> out_names = { "output" };
            parallax_outputs = cached_unet_parallax_.Run(inputs, in_names, out_names);
            parallax_ok = !parallax_outputs.empty();
        }

        ao_thread.join();
        metallic_thread.join();
        roughness_thread.join();
    }

    if (!parallax_ok) { Msg("! [PBRPipeline] Stage2: UNet Parallax failed"); return result; }
    result.parallax = std::move(parallax_outputs[0]);
    if (!ao_ok) { Msg("! [PBRPipeline] Stage2: UNet AO failed"); return result; }
    result.ao = std::move(ao_outputs[0]);
    if (!metallic_ok) { Msg("! [PBRPipeline] Stage2: UNet Metallic failed"); return result; }
    result.metallic = std::move(metallic_outputs[0]);
    if (!roughness_ok) { Msg("! [PBRPipeline] Stage2: UNet Roughness failed"); return result; }
    result.roughness = std::move(roughness_outputs[0]);

    if (config_.verbose) {
        Msg("[PBRPipeline] Stage2 complete: parallax [%u,%u,%u,%u], AO [%u,%u,%u,%u], metallic [%u,%u,%u,%u], roughness [%u,%u,%u,%u]",
            result.parallax.batch(), result.parallax.channels(), result.parallax.height(), result.parallax.width(),
            result.ao.batch(), result.ao.channels(), result.ao.height(), result.ao.width(),
            result.metallic.batch(), result.metallic.channels(), result.metallic.height(), result.metallic.width(),
            result.roughness.batch(), result.roughness.channels(), result.roughness.height(), result.roughness.width());
    }

    result.success = true;
    return result;
}

bool PBRPipeline::NeedsSingleModelProcessing(u32 width, u32 height) const {
    return (static_cast<u64>(width) * height) > VRAM_SINGLE_MODEL_THRESHOLD;
}

PBRPipeline::Stage2Outputs PBRPipeline::RunStage2SingleModel(
    const Tensor& albedo,
    const Tensor& normal,
    const Tensor& material_logits,
    const Tensor& seg_features)
{
    Stage2Outputs result;

    const u32 H = normal.height();
    const u32 W = normal.width();

    Msg("[PBRPipeline] Stage2 single-model mode for %ux%u", W, H);

    auto prepared = PrepareStage2Inputs(albedo, normal, material_logits, H, W, config_.verbose);

    char res_cache[512];
    FormatResCachePath(res_cache, sizeof(res_cache), trt_cache_path_.c_str(), W, H);

    auto prof_5ch = TRT_ProfileWithFeatures("image", 5, H, W);
    auto prof_12ch = TRT_ProfileWithFeatures("image", STAGE2_MR_INPUT_CH, H, W);

    ResetAllCachedModels();

    auto run_single_model = [&](const char* name, const xr_string& model_path,
                                const std::string& profile, const Tensor& input,
                                const Tensor& features) -> Tensor
    {
        Msg("[PBRPipeline] Stage2 single-model: loading %s @ %ux%u", name, W, H);

        ONNXModelRunner runner;
        if (!runner.LoadModel(model_path.c_str(), config_.use_gpu, res_cache,
                profile.c_str(), profile.c_str(), profile.c_str())) {
            Msg("! [PBRPipeline] Stage2 single-model: failed to load %s", name);
            return {};
        }

        xr_vector<Tensor> inputs = { input, features };
        xr_vector<const char*> in_names = { "image", "seg_features" };
        xr_vector<const char*> out_names = { "output" };
        auto outputs = runner.Run(inputs, in_names, out_names);

        if (outputs.empty()) {
            Msg("! [PBRPipeline] Stage2 single-model: inference failed for %s", name);
            return {};
        }

        Msg("[PBRPipeline] Stage2 single-model: %s complete", name);
        return std::move(outputs[0]);
    };

    result.parallax = run_single_model("unet_parallax", unet_parallax_path_, prof_5ch, prepared.input_5ch, seg_features);
    if (result.parallax.data.empty()) { Msg("! [PBRPipeline] Stage2: UNet Parallax failed (single-model)"); return result; }

    result.ao = run_single_model("unet_ao", unet_ao_path_, prof_5ch, prepared.input_5ch, seg_features);
    if (result.ao.data.empty()) { Msg("! [PBRPipeline] Stage2: UNet AO failed (single-model)"); return result; }

    result.metallic = run_single_model("unet_metallic", unet_metallic_path_, prof_12ch, prepared.input_12ch, seg_features);
    if (result.metallic.data.empty()) { Msg("! [PBRPipeline] Stage2: UNet Metallic failed (single-model)"); return result; }

    result.roughness = run_single_model("unet_roughness", unet_roughness_path_, prof_12ch, prepared.input_12ch, seg_features);
    if (result.roughness.data.empty()) { Msg("! [PBRPipeline] Stage2: UNet Roughness failed (single-model)"); return result; }

    if (config_.verbose) {
        Msg("[PBRPipeline] Stage2 single-model complete: parallax [%u,%u,%u,%u], AO [%u,%u,%u,%u], metallic [%u,%u,%u,%u], roughness [%u,%u,%u,%u]",
            result.parallax.batch(), result.parallax.channels(), result.parallax.height(), result.parallax.width(),
            result.ao.batch(), result.ao.channels(), result.ao.height(), result.ao.width(),
            result.metallic.batch(), result.metallic.channels(), result.metallic.height(), result.metallic.width(),
            result.roughness.batch(), result.roughness.channels(), result.roughness.height(), result.roughness.width());
    }

    result.success = true;
    return result;
}

struct PreparedInputTensors {
    Tensor diffuse;
    Tensor normal;
    Tensor diffuse_rgba;
};

static PreparedInputTensors PrepareInputTensors(const u8* diffuse_data, const u8* normal_data, u32 width, u32 height) {
    PreparedInputTensors result;
    result.diffuse_rgba = Tensor::FromImageData(diffuse_data, width, height, 4);
    Tensor normal_rgba = Tensor::FromImageData(normal_data, width, height, 4);

    const u32 H = result.diffuse_rgba.height();
    const u32 W = result.diffuse_rgba.width();

    result.diffuse = Tensor::Create(1, 3, H, W);
    result.normal = Tensor::Create(1, 3, H, W);

    for (u32 c = 0; c < 3; ++c) {
        for (u32 i = 0; i < H * W; ++i) {
            result.diffuse.data[c * H * W + i] = result.diffuse_rgba.data[c * H * W + i];
        }
    }

    for (u32 i = 0; i < H * W; ++i) {
        result.normal.data[0 * H * W + i] = normal_rgba.data[3 * H * W + i];
        result.normal.data[1 * H * W + i] = normal_rgba.data[2 * H * W + i];
        result.normal.data[2 * H * W + i] = normal_rgba.data[1 * H * W + i];
    }

    return result;
}

PBRPipelineOutputs PBRPipeline::ProcessUnifiedV2(
    const u8* diffuse,
    const u8* normal,
    u32 width,
    u32 height,
    const PBRProcessMetadata* metadata)
{
    PBRPipelineOutputs outputs;
    constexpr u32 TILE = 512;
    constexpr u32 OVERLAP = 64;
    constexpr u32 STRIDE = TILE - OVERLAP;

    if (!cached_pbr_v2_.IsLoaded()) {
        char res_cache[512];
        FormatResCachePath(res_cache, sizeof(res_cache), trt_cache_path_.c_str(), TILE, TILE);
        auto prof = TRT_ProfileSingle("input", 10, TILE, TILE);
        if (!cached_pbr_v2_.LoadModel(pbr_v2_path_.c_str(), config_.use_gpu, res_cache,
                prof.c_str(), prof.c_str(), prof.c_str())) {
            Msg("! [PBRPipeline] Unified v2: failed to load %s", pbr_v2_path_.c_str());
            return outputs;
        }
    }

    const bool has_bump = metadata ? metadata->has_bump : true;
    const float thm_metal = metadata ? metadata->thm_metal_prior : 0.0f;
    const u8* height_data = metadata ? metadata->height_data : nullptr;

    const u32 H = height;
    const u32 W = width;
    const u32 HW = H * W;

    static constexpr float kMean[3] = { 0.485f, 0.456f, 0.406f };
    static constexpr float kStd[3]  = { 0.229f, 0.224f, 0.225f };

    // Build full-res 10-channel input tensor matching pbr_v2/dataset.py
    Tensor full_in = Tensor::Create(1, 10, H, W);
    for (u32 i = 0; i < HW; ++i) {
        const u32 p = i * 4;
        const float r = static_cast<float>(diffuse[p + 0]) / 255.0f;
        const float g = static_cast<float>(diffuse[p + 1]) / 255.0f;
        const float b = static_cast<float>(diffuse[p + 2]) / 255.0f;
        full_in.data[0 * HW + i] = (r - kMean[0]) / kStd[0];
        full_in.data[1 * HW + i] = (g - kMean[1]) / kStd[1];
        full_in.data[2 * HW + i] = (b - kMean[2]) / kStd[2];
        if (has_bump && normal) {
            full_in.data[3 * HW + i] = static_cast<float>(normal[p + 3]) / 127.5f - 1.0f;
            full_in.data[4 * HW + i] = static_cast<float>(normal[p + 2]) / 127.5f - 1.0f;
            full_in.data[5 * HW + i] = static_cast<float>(normal[p + 1]) / 127.5f - 1.0f;
            full_in.data[6 * HW + i] = static_cast<float>(normal[p + 0]) / 255.0f;
            full_in.data[7 * HW + i] = height_data ? (static_cast<float>(height_data[i]) / 127.5f - 1.0f) : 0.0f;
            full_in.data[8 * HW + i] = 1.0f;
        } else {
            full_in.data[3 * HW + i] = 0.0f;
            full_in.data[4 * HW + i] = 0.0f;
            full_in.data[5 * HW + i] = 1.0f;
            full_in.data[6 * HW + i] = 0.0f;
            full_in.data[7 * HW + i] = 0.0f;
            full_in.data[8 * HW + i] = 0.0f;
        }
        full_in.data[9 * HW + i] = thm_metal;
    }

    Tensor out4;
    xr_vector<const char*> in_names = { "input" };
    xr_vector<const char*> out_names = { "output" };

    const u32 workH = std::max(H, TILE);
    const u32 workW = std::max(W, TILE);
    const u32 workHW = workH * workW;
    Tensor work_in = (workH == H && workW == W) ? std::move(full_in) : PreprocessingUtils::Upsample(full_in, workH, workW);

    Tensor work_out;
    if (workH == TILE && workW == TILE) {
        xr_vector<Tensor> ins = { std::move(work_in) };
        auto outs = cached_pbr_v2_.Run(ins, in_names, out_names);
        if (outs.empty()) return outputs;
        work_out = std::move(outs[0]);
    } else {
        std::vector<float> w1d(TILE, 1.0f);
        for (u32 k = 0; k < OVERLAP; ++k) {
            const float ramp = 0.5f - 0.5f * std::cos(3.14159265f * static_cast<float>(k) / static_cast<float>(OVERLAP));
            w1d[k] = ramp;
            w1d[TILE - 1 - k] = ramp;
        }
        std::vector<u32> ys, xs;
        for (u32 y = 0; y + TILE <= workH; y += STRIDE) ys.push_back(y);
        if (ys.empty() || ys.back() + TILE < workH) ys.push_back(workH - TILE);
        for (u32 x = 0; x + TILE <= workW; x += STRIDE) xs.push_back(x);
        if (xs.empty() || xs.back() + TILE < workW) xs.push_back(workW - TILE);

        work_out = Tensor::Create(1, 4, workH, workW);
        std::vector<float> wsum(workHW, 0.0f);
        Tensor patch = Tensor::Create(1, 10, TILE, TILE);

        for (u32 y0 : ys) {
            for (u32 x0 : xs) {
                for (u32 c = 0; c < 10; ++c) {
                    const u32 srcC = c * workHW;
                    const u32 dstC = c * TILE * TILE;
                    for (u32 dy = 0; dy < TILE; ++dy) {
                        std::copy(
                            work_in.data.begin() + srcC + (y0 + dy) * workW + x0,
                            work_in.data.begin() + srcC + (y0 + dy) * workW + x0 + TILE,
                            patch.data.begin() + dstC + dy * TILE
                        );
                    }
                }
                xr_vector<Tensor> ins = { patch };
                auto outs = cached_pbr_v2_.Run(ins, in_names, out_names);
                if (outs.empty()) return outputs;
                const Tensor& tile_out = outs[0];
                for (u32 dy = 0; dy < TILE; ++dy) {
                    const float wy = w1d[dy];
                    for (u32 dx = 0; dx < TILE; ++dx) {
                        const float wt = wy * w1d[dx];
                        const u32 dstIdx = (y0 + dy) * workW + (x0 + dx);
                        const u32 srcIdx = dy * TILE + dx;
                        wsum[dstIdx] += wt;
                        for (u32 c = 0; c < 4; ++c) {
                            work_out.data[c * workHW + dstIdx] += tile_out.data[c * TILE * TILE + srcIdx] * wt;
                        }
                    }
                }
            }
        }
        for (u32 i = 0; i < workHW; ++i) {
            const float invW = 1.0f / std::max(wsum[i], 1e-5f);
            for (u32 c = 0; c < 4; ++c) work_out.data[c * workHW + i] *= invW;
        }
    }
    out4 = (workH == H && workW == W) ? std::move(work_out) : PreprocessingUtils::Upsample(work_out, H, W);

    auto srgbToLin = [](float x) -> float {
        return (x <= 0.04045f) ? (x / 12.92f) : std::pow((x + 0.055f) / 1.055f, 2.4f);
    };
    auto linToSrgb = [](float x) -> float {
        x = std::clamp(x, 0.0f, 1.0f);
        return (x <= 0.0031308f) ? (x * 12.92f) : (1.055f * std::pow(x, 1.0f / 2.4f) - 0.055f);
    };
    auto sigmoidf = [](float x) -> float {
        return 1.0f / (1.0f + std::exp(-std::clamp(x, -20.0f, 20.0f)));
    };

    outputs.albedo    = Tensor::Create(1, 3, H, W);
    outputs.metallic  = Tensor::Create(1, 1, H, W);
    outputs.roughness = Tensor::Create(1, 1, H, W);
    outputs.ao        = Tensor::Create(1, 1, H, W);
    outputs.parallax  = Tensor::Create(1, 1, H, W);

    for (u32 i = 0; i < HW; ++i) {
        const float log_sh = std::clamp(out4.data[0 * HW + i], -0.45f, 0.85f);
        float met = sigmoidf(out4.data[1 * HW + i]);
        if (met < 0.08f) met = 0.0f;
        const float rgh = std::clamp(0.15f + 0.78f * sigmoidf(out4.data[2 * HW + i]), 0.15f, 0.93f);
        const float ao  = std::clamp(0.3f + 0.7f * sigmoidf(out4.data[3 * HW + i]), 0.35f, 1.0f);

        const u32 p = i * 4;
        const float gain = std::exp(log_sh);
        float rl = srgbToLin(static_cast<float>(diffuse[p + 0]) / 255.0f) * gain;
        float gl = srgbToLin(static_cast<float>(diffuse[p + 1]) / 255.0f) * gain;
        float bl = srgbToLin(static_cast<float>(diffuse[p + 2]) / 255.0f) * gain;

        // Bare-metal albedo reflectance floor so exposed steel never renders near-black
        if (met > 0.15f) {
            const float Y = rl * 0.2126f + gl * 0.7152f + bl * 0.0722f;
            const float Ytgt = std::max(Y, 0.24f + 0.35f * (Y / (Y + 0.12f)));
            const float t = std::clamp((met - 0.15f) / 0.50f, 0.0f, 1.0f);
            const float w_mtl = t * t * (3.0f - 2.0f * t);
            const float boost = 1.0f + (std::clamp(Ytgt / std::max(Y, 0.02f), 1.0f, 3.0f) - 1.0f) * w_mtl;
            rl *= boost; gl *= boost; bl *= boost;
        }

        outputs.albedo.data[0 * HW + i] = linToSrgb(std::clamp(rl, 0.0f, 0.95f));
        outputs.albedo.data[1 * HW + i] = linToSrgb(std::clamp(gl, 0.0f, 0.95f));
        outputs.albedo.data[2 * HW + i] = linToSrgb(std::clamp(bl, 0.0f, 0.95f));
        outputs.metallic.data[i]  = met;
        outputs.roughness.data[i] = rgh;
        outputs.ao.data[i]        = ao;
        outputs.parallax.data[i]  = height_data ? (static_cast<float>(height_data[i]) / 255.0f) : 0.5f;
    }

    outputs.outputs_are_probabilities = true;
    outputs.success = true;
    return outputs;
}

PBRPipelineOutputs PBRPipeline::Process(
    const u8* diffuse,
    const u8* normal,
    u32 width,
    u32 height,
    const PBRProcessMetadata* metadata)
{
    PBRPipelineOutputs outputs;

    if (!initialized_) {
        Msg("! [PBRPipeline] Pipeline not initialized");
        return outputs;
    }

    if (width < MIN_AI_RESOLUTION || height < MIN_AI_RESOLUTION) {
        Msg("[PBRPipeline] %ux%u below minimum %u, skipping AI conversion", width, height, MIN_AI_RESOLUTION);
        return outputs;
    }

    if (unified_v2_mode_) {
        return ProcessUnifiedV2(diffuse, normal, width, height, metadata);
    }

    auto tensors = PrepareInputTensors(diffuse, normal, width, height);

    const u32 H = tensors.diffuse.height();
    const u32 W = tensors.diffuse.width();

    if (!EnsureAllModelsLoaded(H, W)) {
        Msg("! [PBRPipeline] Process: Failed to load models for %ux%u", W, H);
        return outputs;
    }

    auto t_stage1_start = std::chrono::high_resolution_clock::now();
    auto stage1 = RunStage1(tensors.diffuse, tensors.normal);
    auto t_stage1_end = std::chrono::high_resolution_clock::now();
    if (!stage1.success) {
        return outputs;
    }

    auto t_stage2_start = std::chrono::high_resolution_clock::now();
    auto stage2 = RunStage2(stage1.albedo, tensors.normal, stage1.material_logits, stage1.seg_features);
    auto t_stage2_end = std::chrono::high_resolution_clock::now();
    if (!stage2.success) {
        return outputs;
    }

    auto stage1_ms = std::chrono::duration_cast<std::chrono::milliseconds>(t_stage1_end - t_stage1_start).count();
    auto stage2_ms = std::chrono::duration_cast<std::chrono::milliseconds>(t_stage2_end - t_stage2_start).count();
    Msg("[PBRPipeline] %ux%u inference: Stage1 %lldms, Stage2 %lldms, total %lldms",
        W, H, stage1_ms, stage2_ms, stage1_ms + stage2_ms);

    outputs.albedo = std::move(stage1.albedo);
    outputs.metallic = std::move(stage2.metallic);
    outputs.roughness = std::move(stage2.roughness);
    outputs.ao = std::move(stage2.ao);
    outputs.parallax = std::move(stage2.parallax);
    outputs.normal = std::move(tensors.normal);
    outputs.success = true;

    return outputs;
}

void PBRPipeline::WarmupTRTEngines(const xr_vector<std::pair<u32, u32>>& dimensions) {
    if (!initialized_) return;
    if (unified_v2_mode_) {
#ifndef XR_PLATFORM_APPLE
        char res_cache[512];
        FormatResCachePath(res_cache, sizeof(res_cache), trt_cache_path_.c_str(), 512, 512);
        auto prof = TRT_ProfileSingle("input", 10, 512, 512);
        Msg("[PBRPipeline] Unified v2: warming single static 512x512 TRT engine...");
        cached_pbr_v2_.LoadModel(pbr_v2_path_.c_str(), config_.use_gpu, res_cache,
            prof.c_str(), prof.c_str(), prof.c_str());
#endif
        return;
    }
    if (dimensions.empty()) return;
#ifdef XR_PLATFORM_APPLE
    Msg("[PBRPipeline] TRT warmup skipped (CoreML/CPU provider)");
    return;
#endif

    struct ModelInfo {
        const char* name;
        const xr_string* path;
        int profile_type;
    };

    const ModelInfo models[] = {
        { "unet_albedo_uncond", &unet_albedo_uncond_path_, 0 },
        { "segformer",          &segformer_path_,          1 },
        { "unet_albedo",        &unet_albedo_path_,        2 },
        { "unet_parallax",      &unet_parallax_path_,      3 },
        { "unet_ao",            &unet_ao_path_,            3 },
        { "unet_metallic",      &unet_metallic_path_,      4 },
        { "unet_roughness",     &unet_roughness_path_,     4 },
    };

    Msg("[PBRPipeline] Warming up TRT engines for %zu resolutions, 7 models each...", dimensions.size());

    for (const auto& [W, H] : dimensions) {
        if (W < MIN_AI_RESOLUTION || H < MIN_AI_RESOLUTION) {
            Msg("[PBRPipeline] Warmup: %ux%u below minimum %u, skipping", W, H, MIN_AI_RESOLUTION);
            continue;
        }

        char res_cache[512];
        FormatResCachePath(res_cache, sizeof(res_cache), trt_cache_path_.c_str(), W, H);

        auto prof_uncond  = TRT_ProfileSingle("image", 6, H, W);
        auto prof_seg     = TRT_ProfileSingle("input", 6, H, W);
        auto prof_albedo  = TRT_ProfileWithFeatures("image", 6, H, W);
        auto prof_5ch     = TRT_ProfileWithFeatures("image", 5, H, W);
        auto prof_12ch    = TRT_ProfileWithFeatures("image", STAGE2_MR_INPUT_CH, H, W);

        u32 cached_engine_count = 0;
        try {
            for (const auto& entry : std::filesystem::directory_iterator(res_cache)) {
                if (entry.path().extension() == ".engine")
                    ++cached_engine_count;
            }
        } catch (const std::filesystem::filesystem_error&) {
        }

        if (cached_engine_count >= 7) {
            Msg("[PBRPipeline] Warmup: %ux%u already cached (%u .engine files), skipping", W, H, cached_engine_count);
            continue;
        }

        Msg("[PBRPipeline] Warmup: %ux%u has %u/7 cached engines, building missing...", W, H, cached_engine_count);

        for (const auto& model : models) {
            const char* prof = nullptr;
            switch (model.profile_type) {
                case 0: prof = prof_uncond.c_str(); break;
                case 1: prof = prof_seg.c_str();    break;
                case 2: prof = prof_albedo.c_str(); break;
                case 3: prof = prof_5ch.c_str();    break;
                case 4: prof = prof_12ch.c_str();   break;
            }

            Msg("[PBRPipeline] Warmup: %s @ %ux%u", model.name, W, H);

            ONNXModelRunner runner;
            if (!runner.LoadModel(model.path->c_str(), config_.use_gpu, res_cache,
                    prof, prof, prof)) {
                Msg("! [PBRPipeline] Warmup failed: %s @ %ux%u", model.name, W, H);
            }
        }

        Msg("[PBRPipeline] Warmup complete for %ux%u", W, H);
    }

    ResetAllCachedModels();

    Msg("[PBRPipeline] TRT engine warmup complete for all resolutions");
}

bool PBRPipeline::NeedsSplitProcessing(u32 width, u32 height) const {
    if (unified_v2_mode_) return false;
    return (static_cast<u64>(width) * height) > VRAM_SPLIT_THRESHOLD;
}

PBRPipeline::Stage1Result PBRPipeline::ProcessStage1(const u8* diffuse, const u8* normal, u32 width, u32 height) {
    Stage1Result result;

    if (!initialized_) {
        Msg("! [PBRPipeline] Pipeline not initialized");
        return result;
    }

    if (width < MIN_AI_RESOLUTION || height < MIN_AI_RESOLUTION) {
        Msg("[PBRPipeline] %ux%u below minimum %u, skipping AI conversion", width, height, MIN_AI_RESOLUTION);
        return result;
    }

    auto tensors = PrepareInputTensors(diffuse, normal, width, height);

    const u32 H = tensors.diffuse.height();
    const u32 W = tensors.diffuse.width();

    if (!EnsureStage1ModelsLoaded(H, W)) {
        Msg("! [PBRPipeline] ProcessStage1: Failed to load Stage1 models for %ux%u", W, H);
        return result;
    }

    auto stage1 = RunStage1(tensors.diffuse, tensors.normal);
    if (!stage1.success)
        return result;

    result.albedo = std::move(stage1.albedo);
    result.normal = std::move(tensors.normal);
    result.material_logits = std::move(stage1.material_logits);
    result.seg_features = std::move(stage1.seg_features);
    result.diffuse_rgba_original = std::move(tensors.diffuse_rgba);
    result.success = true;
    return result;
}

PBRPipelineOutputs PBRPipeline::ProcessStage2(Stage1Result& stage1) {
    PBRPipelineOutputs outputs;

    if (!stage1.success) {
        Msg("! [PBRPipeline] ProcessStage2: Stage1 result is invalid");
        return outputs;
    }

    const u32 H = stage1.normal.height();
    const u32 W = stage1.normal.width();

    Stage2Outputs stage2;

    if (NeedsSingleModelProcessing(W, H)) {
        stage2 = RunStage2SingleModel(stage1.albedo, stage1.normal, stage1.material_logits, stage1.seg_features);
    } else {
        if (!EnsureStage2ModelsLoaded(H, W)) {
            Msg("! [PBRPipeline] ProcessStage2: Failed to load Stage2 models for %ux%u", W, H);
            return outputs;
        }
        stage2 = RunStage2(stage1.albedo, stage1.normal, stage1.material_logits, stage1.seg_features);
    }

    if (!stage2.success)
        return outputs;

    outputs.albedo = std::move(stage1.albedo);
    outputs.metallic = std::move(stage2.metallic);
    outputs.roughness = std::move(stage2.roughness);
    outputs.ao = std::move(stage2.ao);
    outputs.parallax = std::move(stage2.parallax);
    outputs.normal = std::move(stage1.normal);
    outputs.success = true;
    return outputs;
}

bool AreAIModelsAvailable(const char* model_dir) {
    const char* v2_models[] = { "pbr_v2_fp16.onnx", "pbr_v2.onnx" };
    for (const char* v2m : v2_models) {
        xr_string rel = model_dir;
        rel.append("/");
        rel.append(v2m);
        string_path full_path;
        FS.update_path(full_path, "$game_data$", rel.c_str());
        if (FS.exist(full_path))
            return true;
    }

    const char* required_models[] = {
        "segformer.onnx",
        "unet_albedo.onnx",
        "unet_albedo_uncond.onnx",
        "unet_parallax.onnx",
        "unet_ao.onnx",
        "unet_metallic.onnx",
        "unet_roughness.onnx"
    };

    for (const auto& model : required_models) {
        xr_string relative_path = model_dir;
        relative_path.append("/");
        relative_path.append(model);

        string_path full_path;
        FS.update_path(full_path, "$game_data$", relative_path.c_str());

        if (!FS.exist(full_path)) {
            return false;
        }
    }

    return true;
}
}

#else

namespace xray::render::pbr {

bool AreAIModelsAvailable(const char* model_dir) {
    return false;
}

}

#endif
