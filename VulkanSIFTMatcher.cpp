#include "VulkanSIFTMatcher.h"

#include "VulkanMatcherCommon.h"

#include <algorithm>
#include <cmath>
#include <cstring>
#include <stdexcept>
#include <vector>

NSP_VULKAN_LYJ_BEGIN

using namespace matcher;

namespace {

struct alignas(16) SIFTMatcherParams
{
	int kpSz1 = 0;
	int kpSz2 = 0;
	int mutualBestMatch = 0;
	int use3D = 0;

	float distMax = 0.0f;
	float ratioMax = 0.0f;
	float squareDistTh3D = 0.0f;
	float padding0 = 0.0f;

	float Twc1Rows[12]{};
	float Twc2Rows[12]{};
};

static_assert(sizeof(SIFTMatcherParams) == 128, "SIFT matcher UBO layout must match GLSL std140 layout");

void uploadDescriptors(VKBufferDevice& buffer, int descriptorCount, const float* descriptors,
	bool normalizeDescriptors, VkQueue queue)
{
	const size_t valueCount = static_cast<size_t>(descriptorCount) * VKSIFTDESCSIZE;
	if (!normalizeDescriptors) {
		uploadValues(buffer, descriptors, valueCount, queue);
		return;
	}
	static thread_local std::vector<float> prepared;
	prepared.resize(valueCount);
	for (int descriptorIndex = 0; descriptorIndex < descriptorCount; ++descriptorIndex) {
		const float* source = descriptors + static_cast<size_t>(descriptorIndex) * VKSIFTDESCSIZE;
		float* destination = prepared.data() + static_cast<size_t>(descriptorIndex) * VKSIFTDESCSIZE;
		float squareNorm = 0.0f;
		for (int i = 0; i < VKSIFTDESCSIZE; ++i)
			squareNorm += source[i] * source[i];
		const float scale = squareNorm > 0.0f ? 1.0f / std::sqrt(squareNorm) : 0.0f;
		for (int i = 0; i < VKSIFTDESCSIZE; ++i)
			destination[i] = source[i] * scale;
	}
	uploadValues(buffer, prepared.data(), valueCount, queue);
}

} // namespace

class SIFTMatcherVK
{
public:
	SIFTMatcherVK()
	{
		if (!ensureVulkan())
			throw std::runtime_error("failed to initialize Vulkan for SIFT matcher");
	}

	bool matchBF(SIFTMatcherCacheVK& cache, float distMax, float ratioMax,
		char mutualBestMatch, char use3D, float squareDistTh3D)
	{
		if (!valid(cache, distMax, ratioMax, use3D, squareDistTh3D))
			return false;
		build(cache);
		SIFTMatcherParams params;
		params.kpSz1 = cache.kpSz1_;
		params.kpSz2 = cache.kpSz2_;
		params.mutualBestMatch = mutualBestMatch != 0 ? 1 : 0;
		params.use3D = use3D == 1 ? 1 : 0;
		params.distMax = distMax;
		params.ratioMax = ratioMax;
		params.squareDistTh3D = squareDistTh3D;
		makeTransformRows(params.Twc1Rows, cache.Twc1_);
		makeTransformRows(params.Twc2Rows, cache.Twc2_);

		cache.paramsBuffer_->upload(sizeof(params), &params, cache.queue_);
		cache.matchBFImp_->run(*cache.matchBFPipeline_, cache.queue_, cache.kpSz1_);
		return true;
	}

	void downloadResult(SIFTMatcherCacheVK& cache, short* matched2to1, short* matched1to2)
	{
		downloadMatches(*cache.match2to1Buffer_, cache.kpSz1_, cache.kpSz2_, matched2to1, matched1to2);
	}

private:
	bool valid(const SIFTMatcherCacheVK& cache, float distMax, float ratioMax,
		char use3D, float squareDistTh3D) const
	{
		if (cache.queue_ == VK_NULL_HANDLE || !cache.hasDescs1_ || !cache.hasDescs2_ ||
			cache.kpSz1_ <= 0 || cache.kpSz2_ <= 0 ||
			!std::isfinite(distMax) || distMax <= 0.0f ||
			!std::isfinite(ratioMax) || ratioMax <= 0.0f)
			return false;
		if (use3D == 1 && (!cache.hasPcs1_ || !cache.hasPcs2_ ||
			!std::isfinite(squareDistTh3D) || squareDistTh3D < 0.0f))
			return false;
		return true;
	}

	void build(SIFTMatcherCacheVK& cache)
	{
		if (cache.matchBFPipeline_)
			return;
		const std::string path = shaderDirectory() + "/sift/matchBF.comp.spv";
		cache.matchBFPipeline_.reset(new VKPipelineCompute(path));
		cache.matchBFPipeline_->setBufferBinding(0, cache.paramsBuffer_.get());
		cache.matchBFPipeline_->setBufferBinding(1, cache.descs1Buffer_.get());
		cache.matchBFPipeline_->setBufferBinding(2, cache.descs2Buffer_.get());
		cache.matchBFPipeline_->setBufferBinding(3, cache.Pcs1Buffer_.get());
		cache.matchBFPipeline_->setBufferBinding(4, cache.Pcs2Buffer_.get());
		cache.matchBFPipeline_->setBufferBinding(5, cache.match2to1Buffer_.get());
		VK_CHECK_RESULT(cache.matchBFPipeline_->build());
		cache.matchBFImp_ = std::make_shared<MatcherDispatch>();
	}
};

SIFTMatcherCacheVK::SIFTMatcherCacheVK()
{
	init(0);
}

SIFTMatcherCacheVK::SIFTMatcherCacheVK(unsigned int queueIndex)
{
	init(queueIndex);
}

SIFTMatcherCacheVK::~SIFTMatcherCacheVK()
{
	release();
}

void SIFTMatcherCacheVK::init(unsigned int queueIndex)
{
	release();
	if (!ensureVulkan())
		return;
	queueIndex_ = queueIndex;
	queue_ = getComputeQueue(queueIndex_);
	setIdentity(Twc1_);
	setIdentity(Twc2_);
	paramsBuffer_.reset(new VKBufferUniform());
	paramsBuffer_->resize(sizeof(SIFTMatcherParams));
	initializeComputeBuffer(descs1Buffer_, VKSIFTKPSIZE * VKSIFTDESCSIZE * sizeof(float));
	initializeComputeBuffer(descs2Buffer_, VKSIFTKPSIZE * VKSIFTDESCSIZE * sizeof(float));
	initializeComputeBuffer(Pcs1Buffer_, VKSIFTKPSIZE * 3 * sizeof(float));
	initializeComputeBuffer(Pcs2Buffer_, VKSIFTKPSIZE * 3 * sizeof(float));
	match2to1Buffer_ = std::make_shared<VKBufferHostStorage>(true);
	match2to1Buffer_->resize(VKSIFTKPSIZE * sizeof(int));
}

void SIFTMatcherCacheVK::release()
{
	destroyPtr(matchBFImp_);
	destroyPtr(matchBFPipeline_);
	destroyPtr(paramsBuffer_);
	destroyPtr(descs1Buffer_);
	destroyPtr(descs2Buffer_);
	destroyPtr(Pcs1Buffer_);
	destroyPtr(Pcs2Buffer_);
	destroyPtr(match2to1Buffer_);
	queue_ = VK_NULL_HANDLE;
	kpSz1_ = 0;
	kpSz2_ = 0;
	hasDescs1_ = false;
	hasDescs2_ = false;
	hasPcs1_ = false;
	hasPcs2_ = false;
}

void SIFTMatcherCacheVK::upload1(int kpSize, const float* Twc, const float* descriptors,
	const float* Pcs, bool normalizeDescriptors)
{
	hasDescs1_ = descriptors != nullptr;
	hasPcs1_ = Pcs != nullptr;
	kpSz1_ = hasDescs1_ ? std::clamp(kpSize, 0, VKSIFTKPSIZE) : 0;
	copyTransform(Twc1_, Twc);
	if (kpSz1_ == 0 || queue_ == VK_NULL_HANDLE)
		return;
	if (Pcs)
		uploadValues(*Pcs1Buffer_, Pcs, static_cast<size_t>(kpSz1_) * 3, queue_);
	uploadDescriptors(*descs1Buffer_, kpSz1_, descriptors, normalizeDescriptors, queue_);
}

void SIFTMatcherCacheVK::upload2(int kpSize, const float* Twc, const float* descriptors,
	const float* Pcs, bool normalizeDescriptors)
{
	hasDescs2_ = descriptors != nullptr;
	hasPcs2_ = Pcs != nullptr;
	kpSz2_ = hasDescs2_ ? std::clamp(kpSize, 0, VKSIFTKPSIZE) : 0;
	copyTransform(Twc2_, Twc);
	if (kpSz2_ == 0 || queue_ == VK_NULL_HANDLE)
		return;
	if (Pcs)
		uploadValues(*Pcs2Buffer_, Pcs, static_cast<size_t>(kpSz2_) * 3, queue_);
	uploadDescriptors(*descs2Buffer_, kpSz2_, descriptors, normalizeDescriptors, queue_);
}

void SIFTMatcherCacheVK::upload1(int kpSize, const float* descriptors, bool normalizeDescriptors)
{
	upload1(kpSize, nullptr, descriptors, nullptr, normalizeDescriptors);
}

void SIFTMatcherCacheVK::upload2(int kpSize, const float* descriptors, bool normalizeDescriptors)
{
	upload2(kpSize, nullptr, descriptors, nullptr, normalizeDescriptors);
}

namespace {

void clearMatchResult(SIFTMatcherCacheVK& cache, short* matched2to1, short* matched1to2)
{
	if (matched2to1)
		std::fill(matched2to1, matched2to1 + cache.kpSz1_, static_cast<short>(-1));
	if (matched1to2)
		std::fill(matched1to2, matched1to2 + cache.kpSz2_, static_cast<short>(-1));
}

} // namespace

VULKAN_LYJ_API void* initSIFTMatcherVK()
{
	try {
		return new SIFTMatcherVK();
	}
	catch (const std::exception&) {
		return nullptr;
	}
}

VULKAN_LYJ_API void matchBFVK(void* handle, SIFTMatcherCacheVK& cache,
	short* matched2to1, short* matched1to2,
	float distMax, float ratioMax, char mutualBestMatch, char use3D, float squareDistTh3D)
{
	clearMatchResult(cache, matched2to1, matched1to2);
	if (!handle || !matched2to1)
		return;
	auto* matcher = static_cast<SIFTMatcherVK*>(handle);
	if (!matcher->matchBF(cache, distMax, ratioMax, mutualBestMatch, use3D, squareDistTh3D))
		return;
	matcher->downloadResult(cache, matched2to1, matched1to2);
}

VULKAN_LYJ_API void releaseSIFTMatcherVK(void* handle)
{
	delete static_cast<SIFTMatcherVK*>(handle);
}

NSP_VULKAN_LYJ_END
