#include "ProjectorVK.h"

#include <algorithm>
#include <future>
#include <chrono>

NSP_VULKAN_LYJ_BEGIN

namespace {

    template <typename T>
    void destroyPtr(std::shared_ptr<T>& ptr)
    {
        if (ptr) {
            ptr->destroy();
            ptr.reset();
        }
    }

    uint32_t getAvailableProjectorQueueCount()
    {
        auto* lyjVK = GetLYJVKInstance();
        if (lyjVK->m_queueIndices.graphicsFamily != lyjVK->m_queueIndices.computeFamily)
            return 0;
        return static_cast<uint32_t>(lyjVK->m_graphicQueues.size());
    }

    void setDispatchSize(VKPipelineCompute& pipeline, uint32_t count)
    {
        constexpr uint32_t localSize = ProjectorCacheVK::kernel_;
        // The shaders use a grid-stride loop for meshes larger than one dispatch.
        constexpr uint32_t maxInvocations = 65535 * localSize;
        pipeline.setRunKernel(std::min(count, maxInvocations), 1, 1, localSize, 1, 1);
    }

    void setCameraParameters(UBOProjectCompute& compute, UBOProjectGraph& graph,
        const float* camera, int w, int h, CameraModel model)
    {
        compute.w = w;
        compute.h = h;
        compute.dStep = (compute.w * compute.h) / ProjectorCacheVK::kernel_;
        compute.fx = camera[0];
        compute.fy = camera[1];
        compute.cx = camera[2];
        compute.cy = camera[3];
        compute.cameraModel = static_cast<uint32_t>(model);
        if (model == CameraModel::Fisheye)
            std::copy_n(camera + 4, 4, compute.distortion);
        else
            std::fill_n(compute.distortion, 4, 0.0f);
        graph.halfW = w / 2.0f;
        graph.halfH = h / 2.0f;
        graph.fx = camera[0];
        graph.fy = camera[1];
        graph.cx = camera[2];
        graph.cy = camera[3];
        graph.cameraModel = static_cast<uint32_t>(model);
        if (model == CameraModel::Fisheye)
        {
            graph.k1 = camera[4];
            graph.k2 = camera[5];
            graph.k3 = camera[6];
            graph.k4 = camera[7];
        }
        else
        {
            graph.k1 = graph.k2 = graph.k3 = graph.k4 = 0.0f;
        }
    }

    void buildProjectorCache(ProjectorVK& projector, ProjectorCacheVK& cache, int w, int h)
    {
        if (cache.PSize_ != projector.PSize || cache.fSize_ != projector.fSize ||
            cache.w_ != w || cache.h_ != h || !cache.TBuffer ||
            (cache.built_ && cache.boundVertices.lock() != projector.PwsBuffer)) {
            cache.init(projector.PSize, projector.fSize, w, h, cache.queueIndex_);
        }
        if (cache.built_)
            return;

        cache.uboComCPU_ = projector.uboComCPU_;
        cache.uboGraphCPU_ = projector.uboGraphCPU_;
        cache.uboCom->resize(sizeof(UBOProjectCompute));
        cache.uboGraph->resize(sizeof(UBOProjectGraph));

        LYJ_VK::ClassResolver classResolver;
        classResolver.addBindingDescriptor(0, 3 * sizeof(float));
        classResolver.addAttributeDescriptor(0, 0, VK_FORMAT_R32G32B32_SFLOAT, 0);

        cache.comTransV.reset(new LYJ_VK::VKPipelineCompute(shaderDirectory() + "/compute/transformProjectV.comp.spv"));
        cache.comTransV->setBufferBinding(0, cache.uboCom.get());
        cache.comTransV->setBufferBinding(1, projector.PwsBuffer.get());
        cache.comTransV->setBufferBinding(2, cache.uvPsBuffer.get());
        cache.comTransV->setBufferBinding(3, cache.TBuffer.get());
        setDispatchSize(*cache.comTransV, projector.PSize);
        VK_CHECK_RESULT(cache.comTransV->build());

        cache.comTransN.reset(new LYJ_VK::VKPipelineCompute(shaderDirectory() + "/compute/transformN.comp.spv"));
        cache.comTransN->setBufferBinding(0, cache.uboCom.get());
        cache.comTransN->setBufferBinding(1, projector.fnsBuffer.get());
        cache.comTransN->setBufferBinding(2, cache.fncsBuffer.get());
        cache.comTransN->setBufferBinding(3, cache.TBuffer.get());
        setDispatchSize(*cache.comTransN, projector.fSize);
        VK_CHECK_RESULT(cache.comTransN->build());

        // Per-face camera-space plane offset d = n_cam . p_cam(vertex a) used by
        // the per-pixel ray-plane depth (matches the CUDA projector).
        cache.comTransD.reset(new LYJ_VK::VKPipelineCompute(shaderDirectory() + "/compute/transformFaceD.comp.spv"));
        cache.comTransD->setBufferBinding(0, cache.uboCom.get());
        cache.comTransD->setBufferBinding(1, projector.PwsBuffer.get());
        cache.comTransD->setBufferBinding(2, projector.fnsBuffer.get());
        cache.comTransD->setBufferBinding(3, cache.TBuffer.get());
        cache.comTransD->setBufferBinding(4, projector.fsBuffer.get());
        cache.comTransD->setBufferBinding(5, cache.faceDBuffer.get());
        setDispatchSize(*cache.comTransD, projector.fSize);
        VK_CHECK_RESULT(cache.comTransD->build());

        cache.graphDepth.reset(new LYJ_VK::VKPipelineGraphics(shaderDirectory() + "/texture/depths.vert.spv", shaderDirectory() + "/texture/depths.frag.spv", 1));
        cache.graphDepth->setBufferBinding(0, cache.uboGraph.get());
        cache.graphDepth->setBufferBinding(1, cache.fncsBuffer.get());
        cache.graphDepth->setBufferBinding(2, cache.selectedFaceIdsBuffer.get());
        cache.graphDepth->setBufferBinding(3, projector.fsBuffer.get());
        cache.graphDepth->setBufferBinding(4, cache.pointMaskBuffer.get());
        cache.graphDepth->setBufferBinding(5, cache.faceDBuffer.get());
        cache.graphDepth->setVertexBuffer(cache.uvPsBuffer.get(), projector.PSize, classResolver);
        cache.graphDepth->setIndexBuffer(projector.fsBuffer.get(), projector.fSize * 3);
        cache.graphDepth->setImage(0, 0, cache.fIdsImgBuffer);
        cache.graphDepth->setDepthImage(cache.depthsImgBuffer);
        VK_CHECK_RESULT(cache.graphDepth->build());

        auto depthImage = cache.graphDepth->getDepthImage();
        depthImage->getImageInfo()->imageLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
        cache.fIdsImgBuffer->getImageInfo()->imageLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;

        cache.comResolveDepth.reset(new LYJ_VK::VKPipelineCompute(shaderDirectory() + "/compute/resolveDepth.comp.spv"));
        cache.comResolveDepth->setBufferBinding(0, cache.uboCom.get());
        cache.comResolveDepth->setBufferBinding(1, cache.depthsImgBuffer.get());
        cache.comResolveDepth->setBufferBinding(2, cache.fIdsImgBuffer.get());
        cache.comResolveDepth->setBufferBinding(3, cache.fncsBuffer.get());
        cache.comResolveDepth->setBufferBinding(4, cache.selectedFaceIdsBuffer.get());
        cache.comResolveDepth->setBufferBinding(5, cache.resolvedDepthsBuffer.get());
        cache.comResolveDepth->setBufferBinding(6, cache.resolvedFIdsBuffer.get());
        setDispatchSize(*cache.comResolveDepth, static_cast<uint32_t>(w) * static_cast<uint32_t>(h));
        VK_CHECK_RESULT(cache.comResolveDepth->build());

        cache.submission = std::make_shared<VKImp>(0);
        cache.boundVertices = projector.PwsBuffer;
        cache.built_ = true;
    }

    enum ProjectOutput : uint32_t {
        Depth = 1, FaceIds = 2, VisiblePoints = 4, VisibleFaces = 8
    };

    void ensureVisibilityPipelines(ProjectorVK& projector, ProjectorCacheVK& cache, bool selected, bool checkFaces)
    {
        auto& points = selected ? cache.comCheckSelectedV : cache.comCheckV;
        if (!points) {
            cache.PValidsBuffer->resize(cache.PValidsBufferSize);
            if (!cache.PValidsBuffer->getBuffer())
                throw std::bad_alloc();
            const char* shader = selected ? "checkSelectedV2UVZ.comp.spv" : "checkV2UVZ.comp.spv";
            points = std::make_shared<VKPipelineCompute>(shaderDirectory() + "/compute/" + shader);
            points->setBufferBinding(0, cache.uboCom.get());
            points->setBufferBinding(1, cache.uvPsBuffer.get());
            points->setBufferBinding(2, cache.resolvedDepthsBuffer.get());
            points->setBufferBinding(3, cache.PValidsBuffer.get());
            if (selected) {
                points->setBufferBinding(4, projector.fsBuffer.get());
                points->setBufferBinding(5, cache.selectedFaceIdsBuffer.get());
                points->setBufferBinding(6, cache.selectedPointIdsBuffer.get());
                points->setBufferBinding(7, cache.resolvedFIdsBuffer.get());
            }
            else {
                points->setBufferBinding(4, cache.resolvedFIdsBuffer.get());
            }
            VK_CHECK_RESULT(points->build());
        }

        auto& faces = selected ? cache.comCheckSelectedF : cache.comCheckF;
        if (checkFaces && !faces) {
            cache.fValidsBuffer->resize(cache.fValidsBufferSize);
            if (!cache.fValidsBuffer->getBuffer())
                throw std::bad_alloc();
            const char* shader = selected ? "checkSelectedF2UVZ.comp.spv" : "checkF2UVZ.comp.spv";
            faces = std::make_shared<VKPipelineCompute>(shaderDirectory() + "/compute/" + shader);
            faces->setBufferBinding(0, cache.uboCom.get());
            faces->setBufferBinding(2, cache.PValidsBuffer.get());
            faces->setBufferBinding(3, projector.fsBuffer.get());
            faces->setBufferBinding(4, cache.fValidsBuffer.get());
            if (selected)
                faces->setBufferBinding(5, cache.selectedFaceIdsBuffer.get());
            faces->setBufferBinding(selected ? 6 : 5, cache.pointMaskBuffer.get());
            VK_CHECK_RESULT(faces->build());
        }
    }

    void prepareCommands(ProjectorVK& projector, ProjectorCacheVK& cache, uint32_t outputs)
    {
        const auto& params = cache.uboComCPU_;
        const bool useFaceIds = params.useFaceIds != 0;
        const bool usePointIds = params.usePointIds != 0;
        const bool selected = useFaceIds || usePointIds;
        const bool checkVisibility = (outputs & (VisiblePoints | VisibleFaces)) != 0;
        const bool checkFaces = (outputs & VisibleFaces) != 0;
        const uint32_t indexCount = params.projectFSize * 3;
        const uint32_t pointCount = useFaceIds && !usePointIds ? params.projectFSize : params.projectPSize;
        if (cache.recordedOutputs == outputs && cache.recordedIndexCount == indexCount &&
            cache.recordedPointCount == pointCount && cache.recordedFaceSelection == useFaceIds &&
            cache.recordedPointSelection == usePointIds)
            return;

        cache.recordedOutputs = 0;
        auto& commands = cache.commands;
        commands.clear();
        if (checkVisibility) {
            ensureVisibilityPipelines(projector, cache, selected, checkFaces);
            commands.add(std::make_shared<VKCommandFiller>(cache.PValidsBuffer->getBuffer(), cache.PValidsBufferSize));
            if (checkFaces)
                commands.add(std::make_shared<VKCommandFiller>(cache.fValidsBuffer->getBuffer(), cache.fValidsBufferSize));
        }
        commands.add(cache.comTransV);
        commands.add(cache.comTransN);
        commands.add(cache.comTransD);
        commands.add(std::make_shared<VKCommandBufferBarrier>(
            std::vector<VkBuffer>{ cache.uvPsBuffer->getBuffer(), cache.fncsBuffer->getBuffer(), cache.faceDBuffer->getBuffer() },
            VK_ACCESS_SHADER_WRITE_BIT, VK_ACCESS_VERTEX_ATTRIBUTE_READ_BIT | VK_ACCESS_SHADER_READ_BIT,
            VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT,
            VK_PIPELINE_STAGE_VERTEX_INPUT_BIT | VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT | VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT));
        commands.add(cache.graphDepth);
        const auto& depth = cache.depthsImgBuffer;
        commands.add(std::make_shared<VKCommandImageBarrier>(
            std::vector<VkImage>{ depth->getImage() }, std::vector<VkImageSubresourceRange>{ depth->getSubresource() },
            VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT, VK_ACCESS_SHADER_READ_BIT,
            VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL,
            VK_PIPELINE_STAGE_EARLY_FRAGMENT_TESTS_BIT | VK_PIPELINE_STAGE_LATE_FRAGMENT_TESTS_BIT,
            VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT));
        const auto& faceIdImage = cache.fIdsImgBuffer;
        commands.add(std::make_shared<VKCommandImageBarrier>(
            std::vector<VkImage>{ faceIdImage->getImage() }, std::vector<VkImageSubresourceRange>{ faceIdImage->getSubresource() },
            VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT, VK_ACCESS_SHADER_READ_BIT,
            VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL,
            VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT,
            VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT));
        commands.add(cache.comResolveDepth);
        commands.add(std::make_shared<VKCommandBufferBarrier>(
            std::vector<VkBuffer>{ cache.resolvedDepthsBuffer->getBuffer(), cache.resolvedFIdsBuffer->getBuffer() },
            VK_ACCESS_SHADER_WRITE_BIT, VK_ACCESS_SHADER_READ_BIT | VK_ACCESS_TRANSFER_READ_BIT,
            VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT,
            VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT | VK_PIPELINE_STAGE_TRANSFER_BIT));

        if (checkVisibility) {
            commands.add(std::make_shared<VKCommandMemoryBarrier>(
                VK_ACCESS_TRANSFER_WRITE_BIT, VK_ACCESS_SHADER_READ_BIT | VK_ACCESS_SHADER_WRITE_BIT,
                VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT));
            const auto& points = selected ? cache.comCheckSelectedV : cache.comCheckV;
            setDispatchSize(*points, pointCount);
            commands.add(points);
            if (checkFaces) {
                commands.add(std::make_shared<VKCommandBufferBarrier>(
                    std::vector<VkBuffer>{ cache.PValidsBuffer->getBuffer() },
                    VK_ACCESS_SHADER_WRITE_BIT, VK_ACCESS_SHADER_READ_BIT,
                    VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT));
                const auto& faces = selected ? cache.comCheckSelectedF : cache.comCheckF;
                setDispatchSize(*faces, params.projectFSize);
                commands.add(faces);
            }
        }

        const size_t pixelCount = static_cast<size_t>(cache.w_) * cache.h_;
        if (outputs & Depth)
            cache.depths_.resize(pixelCount);
        if (outputs & FaceIds)
            cache.fIds_.resize(pixelCount);
        if (outputs & VisiblePoints)
            cache.PValids_.resize(cache.PSize_);
        if (checkFaces)
            cache.fValids_.resize(cache.fSize_);

        cache.depthReadback = (outputs & Depth) ? cache.resolvedDepthsBuffer->appendDownload(commands, cache.resolvedBufferSize) : nullptr;
        cache.faceIdReadback = (outputs & FaceIds) ? cache.resolvedFIdsBuffer->appendDownload(commands, cache.resolvedBufferSize) : nullptr;
        cache.pointReadback = (outputs & VisiblePoints) ? cache.PValidsBuffer->appendDownload(commands, cache.PValidsBufferSize) : nullptr;
        cache.faceReadback = checkFaces ? cache.fValidsBuffer->appendDownload(commands, cache.fValidsBufferSize) : nullptr;
        cache.submission->setCmds({ &commands });
        cache.recordedIndexCount = indexCount;
        cache.recordedPointCount = pointCount;
        cache.recordedFaceSelection = useFaceIds;
        cache.recordedPointSelection = usePointIds;
        cache.recordedOutputs = outputs;
    }

    bool prepareSelectedFaces(ProjectorVK& projector, ProjectorCacheVK& cache, std::vector<uint32_t>* faceIds)
    {
        if (faceIds == nullptr)
            return false;

        cache.selectedFaceIds_.clear();
        cache.selectedIndices_.clear();
        auto& used = cache.usedFaces_;
        used.assign(faceIds->empty() ? 0 : projector.fSize, false);
        cache.selectedFaceIds_.reserve(std::min<size_t>(faceIds->size(), projector.fSize));
        cache.selectedIndices_.reserve(std::min<size_t>(faceIds->size(), projector.fSize) * 3);

        for (uint32_t fid : *faceIds) {
            if (fid >= projector.fSize || used[fid])
                continue;
            used[fid] = 1;
            cache.selectedFaceIds_.push_back(fid);
            const size_t faceOffset = static_cast<size_t>(fid) * 3;
            cache.selectedIndices_.push_back(projector.faces_[faceOffset + 0]);
            cache.selectedIndices_.push_back(projector.faces_[faceOffset + 1]);
            cache.selectedIndices_.push_back(projector.faces_[faceOffset + 2]);
        }

        cache.selectedIndexCount = static_cast<uint32_t>(cache.selectedIndices_.size());
        cache.uboComCPU_.useFaceIds = 1;
        cache.uboComCPU_.projectFSize = static_cast<uint32_t>(cache.selectedFaceIds_.size());
        cache.uboComCPU_.projectFStep = (cache.uboComCPU_.projectFSize + cache.kernel_ - 1) / cache.kernel_;

        // Empty draws still need a valid index buffer.
        if (cache.selectedIndexCount)
            cache.graphDepth->setIndexBuffer(cache.selectedIndBuffer.get(), cache.selectedIndexCount);
        else
            cache.graphDepth->setIndexBuffer(projector.fsBuffer.get(), 0);
        return true;
    }

    bool prepareSelectedPoints(ProjectorVK& projector, ProjectorCacheVK& cache, std::vector<uint32_t>* pointIds)
    {
        if (pointIds == nullptr)
            return false;

        cache.selectedPointIds_.clear();
        cache.pointMask_.assign(cache.pointMaskBufferSize / sizeof(uint32_t), 0);
        cache.selectedPointIds_.reserve(std::min<size_t>(pointIds->size(), projector.PSize));

        for (uint32_t pid : *pointIds) {
            if (pid >= projector.PSize)
                continue;
            auto& word = cache.pointMask_[pid / 32];
            const uint32_t bit = 1u << (pid % 32);
            if (word & bit)
                continue;
            word |= bit;
            cache.selectedPointIds_.push_back(pid);
        }

        cache.uboComCPU_.usePointIds = 1;
        cache.uboComCPU_.projectPSize = static_cast<uint32_t>(cache.selectedPointIds_.size());
        cache.uboComCPU_.projectPStep = (cache.uboComCPU_.projectPSize + cache.kernel_ - 1) / cache.kernel_;

        return true;
    }

    void uploadSelection(ProjectorCacheVK& cache, bool useFaces, bool usePoints, bool checkVisibility)
    {
        bool resized = false;
        auto upload = [&](VKBufferHostStorage& buffer, std::vector<uint32_t>& values, VkDeviceSize limit) {
            const VkDeviceSize bytes = values.size() * sizeof(uint32_t);
            // The descriptor range may be smaller than the aligned allocation.
            const VkDeviceSize range = buffer.getBufferInfo()->range;
            if (bytes > range) {
                const VkDeviceSize capacity = std::max(bytes, std::min(limit, range + range / 2));
                buffer.resize(capacity);
                if (!buffer.getBuffer()) {
                    // A failed resize invalidates bindings to the previous allocation.
                    cache.release();
                    throw std::bad_alloc();
                }
                resized = true;
            }
            buffer.upload(bytes, values.data());
        };
        if (useFaces) {
            upload(*cache.selectedFaceIdsBuffer, cache.selectedFaceIds_, cache.selectedFaceIdsBufferSize);
            upload(*cache.selectedIndBuffer, cache.selectedIndices_, cache.selectedIndBufferSize);
        }
        if (usePoints) {
            upload(*cache.pointMaskBuffer, cache.pointMask_, cache.pointMaskBufferSize);
            if (checkVisibility)
                upload(*cache.selectedPointIdsBuffer, cache.selectedPointIds_, cache.selectedPointIdsBufferSize);
        }

        if (resized) {
            cache.recordedOutputs = 0;
            cache.graphDepth->updateDescriptorSets();
            if (cache.comResolveDepth)
                cache.comResolveDepth->updateDescriptorSets();
            if (cache.comCheckSelectedV)
                cache.comCheckSelectedV->updateDescriptorSets();
            if (cache.comCheckSelectedF)
                cache.comCheckSelectedF->updateDescriptorSets();
            if (cache.comCheckF)
                cache.comCheckF->updateDescriptorSets();
        }
    }

// 逐阶段计时默认关闭（每帧多次 std::cout + endl 刷屏非常拖慢性能）；
// 需要时用 -DVULKAN_LYJ_PROJECTOR_PROFILE=ON 配置 CMake 打开
#ifdef VULKAN_LYJ_PROJECTOR_PROFILE
    class ScopedProjectTimer
    {
    public:
        explicit ScopedProjectTimer(const char* name)
            : name_(name), begin_(std::chrono::steady_clock::now())
        {
        }

        ~ScopedProjectTimer()
        {
            const auto end = std::chrono::steady_clock::now();
            std::cout << name_ << ": " << std::chrono::duration<double, std::milli>(end - begin_).count() << " ms" << std::endl;
        }

    private:
        const char* name_;
        std::chrono::steady_clock::time_point begin_;
    };

#define LYJ_PROFILE_SCOPE(name) ScopedProjectTimer scopedProjectTimer##__LINE__(name)
#else
#define LYJ_PROFILE_SCOPE(name)
#endif

} // namespace

ProjectorCacheVK::ProjectorCacheVK(unsigned int _PSize, unsigned int _fSize, int _w, int _h, uint32_t _queueIndex)
    :PSize_(_PSize), fSize_(_fSize), w_(_w), h_(_h), queueIndex_(_queueIndex)
{
    init(PSize_, fSize_, w_, h_, queueIndex_);
}
ProjectorCacheVK::~ProjectorCacheVK()
{
}
void ProjectorCacheVK::init(unsigned int _PSize, unsigned int _fSize, int _w, int _h, uint32_t _queueIndex)
{
    release();
    PSize_ = _PSize;
    fSize_ = _fSize;
    w_ = _w;
    h_ = _h;
    queueIndex_ = _queueIndex;

    auto* lyjVK = GetLYJVKInstance();
    queue = lyjVK->getComputeQueue(queueIndex_);
    graphicQueue = lyjVK->getGraphicQueue(queueIndex_);
    if (queue == VK_NULL_HANDLE)
        queue = lyjVK->getComputeQueue(0);
    if (graphicQueue == VK_NULL_HANDLE)
        graphicQueue = lyjVK->getGraphicQueue(0);
    fence_.reset(new LYJ_VK::VKFence());

    PBufferSize = static_cast<VkDeviceSize>(PSize_) * 3 * sizeof(float);
    fBufferSize = static_cast<VkDeviceSize>(fSize_) * 3 * sizeof(uint32_t);
    fIdsBufferSize = static_cast<VkDeviceSize>(w_) * h_ * sizeof(uint32_t);
    resolvedBufferSize = static_cast<VkDeviceSize>(w_) * h_ * sizeof(float);
    PValidsBufferSize = PSize_ * sizeof(uint32_t);
    fValidsBufferSize = fSize_ * sizeof(uint32_t);
    selectedFaceIdsBufferSize = fValidsBufferSize;
    selectedPointIdsBufferSize = PValidsBufferSize;
    pointMaskBufferSize = ((static_cast<VkDeviceSize>(PSize_) + 31) / 32) * sizeof(uint32_t);
    selectedIndBufferSize = fBufferSize;
    selectedIndexCount = 0;

    usedFaces_.clear();
    fIds_.clear();
    depths_.clear();
    PValids_.clear();
    fValids_.clear();
    selectedFaceIds_.clear();
    selectedIndices_.clear();
    selectedPointIds_.clear();
    pointMask_.clear();

    TBuffer = std::make_shared<VKBufferHostStorage>();
    TBuffer->resize(12 * sizeof(float));
    uboCom.reset(new LYJ_VK::VKBufferUniform());
    uboGraph.reset(new LYJ_VK::VKBufferUniform());

    uvPsBuffer.reset(new LYJ_VK::VKBufferCompute());
    uvPsBuffer->resize(PBufferSize);
    fncsBuffer.reset(new LYJ_VK::VKBufferCompute());
    fncsBuffer->resize(fBufferSize);
    faceDBuffer.reset(new LYJ_VK::VKBufferCompute());
    faceDBuffer->resize(fBufferSize);
    resolvedDepthsBuffer.reset(new LYJ_VK::VKBufferCompute());
    resolvedDepthsBuffer->resize(resolvedBufferSize);
    resolvedFIdsBuffer.reset(new LYJ_VK::VKBufferCompute());
    resolvedFIdsBuffer->resize(resolvedBufferSize);

    PValidsBuffer.reset(new LYJ_VK::VKBufferCompute());
    fValidsBuffer.reset(new LYJ_VK::VKBufferCompute());
    // Keep inactive shader bindings valid until the first selection needs real storage.
    selectedFaceIdsBuffer = std::make_shared<VKBufferHostStorage>();
    selectedFaceIdsBuffer->resize(sizeof(uint32_t));
    selectedPointIdsBuffer = std::make_shared<VKBufferHostStorage>();
    selectedPointIdsBuffer->resize(sizeof(uint32_t));
    pointMaskBuffer = std::make_shared<VKBufferHostStorage>();
    pointMaskBuffer->resize(sizeof(uint32_t));
    selectedIndBuffer = std::make_shared<VKBufferHostStorage>();
    selectedIndBuffer->getBufferUsageFlags() |= VK_BUFFER_USAGE_INDEX_BUFFER_BIT;
    fIdsImgBuffer.reset(new LYJ_VK::VKBufferColorSamplerImage(w_, h_, 1, 4, LYJ_VK::VKBufferImage::IMAGEVALUETYPE::UINT32));
    depthsImgBuffer.reset(new LYJ_VK::VKBufferDepthImage(w_, h_));
    built_ = false;
}

void ProjectorCacheVK::release()
{
    destroyPtr(submission);
    boundVertices.reset();
    commands.clear();
    depthReadback = faceIdReadback = pointReadback = faceReadback = nullptr;
    recordedOutputs = 0;

    destroyPtr(comTransV);
    destroyPtr(comTransN);
    destroyPtr(graphDepth);
    destroyPtr(comResolveDepth);
    destroyPtr(comCheckV);
    destroyPtr(comCheckF);
    destroyPtr(comCheckSelectedV);
    destroyPtr(comCheckSelectedF);

    destroyPtr(TBuffer);
    destroyPtr(uboCom);
    destroyPtr(uboGraph);
    destroyPtr(uvPsBuffer);
    destroyPtr(fncsBuffer);
    destroyPtr(faceDBuffer);
    destroyPtr(resolvedDepthsBuffer);
    destroyPtr(resolvedFIdsBuffer);
    destroyPtr(PValidsBuffer);
    destroyPtr(fValidsBuffer);
    destroyPtr(selectedFaceIdsBuffer);
    destroyPtr(selectedPointIdsBuffer);
    destroyPtr(pointMaskBuffer);
    destroyPtr(selectedIndBuffer);
    destroyPtr(fIdsImgBuffer);
    destroyPtr(depthsImgBuffer);

    fence_.reset();
    resolvedBufferSize = 0;
    built_ = false;
}

bool ProjectorVK::create(const float* Pws, const unsigned int _PSize,
    const float* centers, const float* fNormals, const unsigned int* faces, const unsigned int _fSize,
    float* camParams, const int w, const int h, CameraModel cameraModel)
{
    if (Pws == nullptr || fNormals == nullptr || faces == nullptr ||
        camParams == nullptr || _PSize == 0 || _fSize == 0 || w <= 0 || h <= 0)
        return false;

    auto* lyjVK = GetLYJVKInstance();
    if (lyjVK->init() != VK_SUCCESS || !getAvailableProjectorQueueCount())
        return false;
    // 重复 create 时先释放上一份资源，否则会泄漏 GPU 内存
    release();

    PSize = _PSize;
    fSize = _fSize;
    w_ = w;
    h_ = h;

    uboComCPU_.vSize = PSize;
    uboComCPU_.fSize = fSize;
    setCameraParameters(uboComCPU_, uboGraphCPU_, camParams, w, h, cameraModel);
    uboComCPU_.vStep = (PSize + kernel_ - 1) / kernel_;
    uboComCPU_.fStep = (fSize + kernel_ - 1) / kernel_;
    uboComCPU_.detd = 0.1f;
    uboComCPU_.maxD = 30.0f;
    uboComCPU_.minD = 0.1f;
    uboComCPU_.csTh = 0.0f;
    uboComCPU_.projectFSize = fSize;
    uboComCPU_.projectFStep = (fSize + kernel_ - 1) / kernel_;
    uboComCPU_.useFaceIds = 0;
    uboComCPU_.projectPSize = PSize;
    uboComCPU_.projectPStep = (PSize + kernel_ - 1) / kernel_;
    uboComCPU_.usePointIds = 0;

    uboGraphCPU_.maxD = uboComCPU_.maxD;
    uboGraphCPU_.csTh = uboComCPU_.csTh;
    uboGraphCPU_.useFaceIds = 0;
    uboGraphCPU_.usePointIds = 0;
    uboGraphCPU_.minD = uboComCPU_.minD;
    uboGraphCPU_.padding2 = 0;

    PBufferSize = uboComCPU_.vSize * 3 * sizeof(float);
    fBufferSize = uboComCPU_.fSize * 3 * sizeof(uint32_t);
    faces_.assign(faces, faces + static_cast<size_t>(fSize) * 3);
    const VkQueue queue = lyjVK->getComputeQueue(0);

    PwsBuffer = std::make_shared<VKBufferCompute>();
    PwsBuffer->upload(PBufferSize, const_cast<float*>(Pws), queue);
    PwsBuffer->releaseBufferCopy();
    fsBuffer = std::make_shared<VKBufferCompute>();
    fsBuffer->getBufferUsageFlags() |= VK_BUFFER_USAGE_INDEX_BUFFER_BIT;
    fsBuffer->upload(fBufferSize, const_cast<unsigned int*>(faces), queue);
    fsBuffer->releaseBufferCopy();
    fnsBuffer = std::make_shared<VKBufferCompute>();
    fnsBuffer->upload(fBufferSize, const_cast<float*>(fNormals), queue);
    fnsBuffer->releaseBufferCopy();
    return true;
}

uint32_t ProjectorVK::getQueueCount() const
{
    return getAvailableProjectorQueueCount();
}

bool ProjectorVK::setCamera(ProjectorCacheVK& cache, const float* camParams, int w, int h,
    CameraModel cameraModel)
{
    if (!PwsBuffer || !camParams || w <= 0 || h <= 0 || !cache.queue || !cache.fence_)
        return false;
    buildProjectorCache(*this, cache, w, h);
    setCameraParameters(cache.uboComCPU_, cache.uboGraphCPU_, camParams, w, h, cameraModel);
    return cache.built_;
}

void ProjectorVK::project(ProjectorCacheVK& cache, float* Tcw, float* depths, unsigned int* fIds,
    char* allVisiblePIds, char* allVisibleFIds, float minD, float maxD, float csTh, float detDTh,
    std::vector<uint32_t>* faceIds, std::vector<uint32_t>* pointIds,
    const int* samplePixels, int sampleCount, float* sampleDepths, unsigned int* sampleFIds)
{
    LYJ_PROFILE_SCOPE("project total");
    const bool sparseSample = samplePixels != nullptr && sampleCount > 0 &&
        sampleDepths != nullptr && sampleFIds != nullptr;
    const uint32_t outputs = (depths ? Depth : 0) | (fIds ? FaceIds : 0) |
        (allVisiblePIds ? VisiblePoints : 0) | (allVisibleFIds ? VisibleFaces : 0) |
        (sparseSample ? static_cast<uint32_t>(Depth | FaceIds) : 0u);
    if (!outputs || !Tcw || !PwsBuffer || !cache.queue || !cache.fence_)
        return;
    if (!cache.built_ || cache.boundVertices.lock() != PwsBuffer)
        buildProjectorCache(*this, cache, w_, h_);
    if (!cache.built_)
        return;

    auto& fence = *cache.fence_;
    const bool useFaceIds = prepareSelectedFaces(*this, cache, faceIds);
    const bool usePointIds = prepareSelectedPoints(*this, cache, pointIds);
    cache.uboComCPU_.minD = minD;
    cache.uboComCPU_.maxD = maxD;
    cache.uboComCPU_.csTh = csTh;
    cache.uboComCPU_.detd = detDTh;
    if (!useFaceIds) {
        cache.uboComCPU_.useFaceIds = 0;
        cache.uboComCPU_.projectFSize = fSize;
        cache.uboComCPU_.projectFStep = (fSize + cache.kernel_ - 1) / cache.kernel_;
        cache.graphDepth->setIndexBuffer(fsBuffer.get(), fSize * 3);
    }
    if (!usePointIds) {
        cache.uboComCPU_.usePointIds = 0;
        cache.uboComCPU_.projectPSize = PSize;
        cache.uboComCPU_.projectPStep = (PSize + cache.kernel_ - 1) / cache.kernel_;
    }
    cache.uboGraphCPU_.maxD = maxD;
    cache.uboGraphCPU_.minD = minD;
    cache.uboGraphCPU_.csTh = csTh;
    cache.uboGraphCPU_.useFaceIds = useFaceIds ? 1 : 0;
    cache.uboGraphCPU_.usePointIds = usePointIds ? 1 : 0;

    {
        LYJ_PROFILE_SCOPE("upload");
        if (useFaceIds || usePointIds)
            uploadSelection(cache, useFaceIds, usePointIds, allVisiblePIds || allVisibleFIds);
        cache.TBuffer->upload(12 * sizeof(float), Tcw);
        cache.uboCom->upload(sizeof(UBOProjectCompute), &cache.uboComCPU_);
        cache.uboGraph->upload(sizeof(UBOProjectGraph), &cache.uboGraphCPU_);
    }
    {
        LYJ_PROFILE_SCOPE("gpu projection and readback");
        prepareCommands(*this, cache, outputs);
        cache.submission->run(cache.queue, fence.ptr());
        fence.wait();
        fence.reset();
    }
    if (sparseSample)
    {
        // Sparse readback: the depth / faceId images were rendered on the GPU
        // but only the requested pixel positions are read on the host.  The
        // staging buffer already holds the full image (device-side copy made
        // by appendDownload); map it and pick the pixels instead of
        // memcpy-ing and converting the whole image on the CPU.
        const uint32_t w = cache.uboComCPU_.w;
        const uint32_t h = cache.uboComCPU_.h;
        const uint64_t pixelCount = static_cast<uint64_t>(w) * static_cast<uint64_t>(h);
        float* depthStage = nullptr;
        unsigned int* idStage = nullptr;
        if (cache.depthReadback)
            depthStage = static_cast<float*>(cache.depthReadback->download(cache.resolvedBufferSize));
        if (cache.faceIdReadback)
            idStage = static_cast<unsigned int*>(cache.faceIdReadback->download(cache.resolvedBufferSize));
        for (int k = 0; k < sampleCount; ++k)
        {
            const long long index = static_cast<long long>(samplePixels[k]);
            float outDepth = FLT_MAX;
            unsigned int outId = UINT_MAX;
            if (index >= 0 && static_cast<uint64_t>(index) < pixelCount)
            {
                const uint32_t i = static_cast<uint32_t>(index);
                if (depthStage)
                {
                    const float d = depthStage[i];
                    if (d != FLT_MAX && d > 0.0f && std::isfinite(d))
                        outDepth = d;
                }
                if (idStage)
                {
                    if (idStage[i] != UINT_MAX)
                        outId = idStage[i];
                }
            }
            sampleDepths[k] = outDepth;
            sampleFIds[k] = outId;
        }
        // erodeDepthEdges() in the dense path invalidates depth pixels near the
        // valid-depth boundary: 10x10 erosion, one iteration, anchor (5,5),
        // border ignored.  Replicate it for the sampled pixels only.
        if (depthStage)
        {
            for (int k = 0; k < sampleCount; ++k)
            {
                if (sampleDepths[k] == FLT_MAX)
                    continue;
                const int sx = samplePixels[k] % static_cast<int>(w);
                const int sy = samplePixels[k] / static_cast<int>(w);
                bool valid = true;
                for (int dy = -5; dy <= 4 && valid; ++dy)
                {
                    const int yy = sy + dy;
                    if (yy < 0 || yy >= static_cast<int>(h))
                        continue;
                    for (int dx = -5; dx <= 4; ++dx)
                    {
                        const int xx = sx + dx;
                        if (xx < 0 || xx >= static_cast<int>(w))
                            continue;
                        const float d = depthStage[static_cast<size_t>(yy) * w + static_cast<size_t>(xx)];
                        if (!(d != FLT_MAX && d > 0.0f && std::isfinite(d)))
                        {
                            valid = false;
                            break;
                        }
                    }
                }
                if (!valid)
                {
                    sampleDepths[k] = FLT_MAX;
                    sampleFIds[k] = UINT_MAX;
                }
            }
        }
        return;
    }
    {
        LYJ_PROFILE_SCOPE("download memcpy");
        if (cache.depthReadback)
            cache.depthReadback->download(cache.resolvedBufferSize, cache.depths_.data());
        if (cache.faceIdReadback)
            cache.faceIdReadback->download(cache.resolvedBufferSize, cache.fIds_.data());
        if (cache.pointReadback)
            cache.pointReadback->download(cache.PValidsBufferSize, cache.PValids_.data());
        if (cache.faceReadback)
            cache.faceReadback->download(cache.fValidsBufferSize, cache.fValids_.data());
    }

    const uint32_t pixelCount = (depths || fIds) ? cache.uboComCPU_.w * cache.uboComCPU_.h : 0;
    auto copyOutputs = [&](uint64_t s, uint64_t e) {
        for (uint64_t i = s; i < e && i < pixelCount; ++i) {
            if (depths) {
                const float d = cache.depths_[i];
                depths[i] = (d != FLT_MAX && d > 0.0f && std::isfinite(d)) ? d : FLT_MAX;
            }
            if (fIds) {
                fIds[i] = cache.fIds_[i];
            }
        }
        const uint64_t ps = std::min<uint64_t>(s, cache.uboComCPU_.vSize);
        const uint64_t pe = std::min<uint64_t>(e, cache.uboComCPU_.vSize);
        if (allVisiblePIds) {
            for (uint64_t i = ps; i < pe; ++i)
                allVisiblePIds[i] = (char)cache.PValids_[i];
        }
        const uint64_t fs = std::min<uint64_t>(s, cache.uboComCPU_.fSize);
        const uint64_t fe = std::min<uint64_t>(e, cache.uboComCPU_.fSize);
        if (allVisibleFIds) {
            for (uint64_t i = fs; i < fe; ++i)
                allVisibleFIds[i] = (char)cache.fValids_[i];
        }
        };

    uint64_t maxSize = pixelCount;
    if (allVisiblePIds)
        maxSize = std::max<uint64_t>(maxSize, cache.uboComCPU_.vSize);
    if (allVisibleFIds)
        maxSize = std::max<uint64_t>(maxSize, cache.uboComCPU_.fSize);
    {
        LYJ_PROFILE_SCOPE("cpu output copy");
        const uint64_t threadCount = std::min<uint64_t>(4, std::max<uint64_t>(1, maxSize / (256 * 1024)));
        if (threadCount <= 1) {
            copyOutputs(0, maxSize);
        }
        else {
            std::vector<std::future<void>> tasks;
            tasks.reserve(static_cast<size_t>(threadCount - 1));
            const uint64_t block = (maxSize + threadCount - 1) / threadCount;
            for (uint64_t t = 1; t < threadCount; ++t) {
                const uint64_t s = t * block;
                const uint64_t e = std::min<uint64_t>(maxSize, s + block);
                tasks.emplace_back(std::async(std::launch::async, copyOutputs, s, e));
            }
            copyOutputs(0, std::min<uint64_t>(maxSize, block));
            for (auto& task : tasks)
                task.get();
        }
    }
}

void ProjectorVK::release()
{
    destroyPtr(PwsBuffer);
    destroyPtr(fsBuffer);
    destroyPtr(fnsBuffer);
}

NSP_VULKAN_LYJ_END
