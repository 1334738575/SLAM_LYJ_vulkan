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
        const uint32_t computeCount = static_cast<uint32_t>(lyjVK->m_computeQueues.size());
        const uint32_t graphicCount = static_cast<uint32_t>(lyjVK->m_graphicQueues.size());
        if (computeCount == 0 || graphicCount == 0)
            return 0;
        return std::min(computeCount, graphicCount);
    }

    void buildProjectorCache(ProjectorVK& projector, ProjectorCacheVK& cache)
    {
        static std::string vulkanHomePath(VULKAN_LYJ_HOME_PATH);
        static std::string shaderPath = vulkanHomePath + "/shader/";

        if (cache.PSize_ != projector.PSize || cache.fSize_ != projector.fSize ||
            cache.w_ != projector.w_ || cache.h_ != projector.h_ || !cache.TBuffer) {
            cache.init(projector.PSize, projector.fSize, projector.w_, projector.h_, cache.queueIndex_);
        }

        cache.uboComCPU_ = projector.uboComCPU_;
        cache.uboGraphCPU_ = projector.uboGraphCPU_;
        cache.uboCom->upload(sizeof(LYJ_VK::UBOProjectCompute), &cache.uboComCPU_, cache.queue);
        cache.uboGraph->upload(sizeof(LYJ_VK::UBOProjectGraph), &cache.uboGraphCPU_, cache.queue);

        LYJ_VK::ClassResolver classResolver;
        classResolver.addBindingDescriptor(0, 3 * sizeof(float));
        classResolver.addAttributeDescriptor(0, 0, VK_FORMAT_R32G32B32_SFLOAT, 0);

        cache.comTransV.reset(new LYJ_VK::VKPipelineCompute(shaderPath + "/compute/transformProjectV.comp.spv"));
        cache.comTransV->setBufferBinding(0, cache.uboCom.get());
        cache.comTransV->setBufferBinding(1, projector.PwsBuffer.get());
        cache.comTransV->setBufferBinding(2, cache.uvPsBuffer.get());
        cache.comTransV->setBufferBinding(3, cache.TBuffer.get());
        cache.comTransV->setRunKernel(cache.kernel_, 1, 1, cache.kernel_, 1, 1);
        VK_CHECK_RESULT(cache.comTransV->build());
        cache.impTransV.reset(new LYJ_VK::VKImp(0));
        cache.impTransV->setCmds({ cache.comTransV.get() });

        cache.comTransF.reset(new LYJ_VK::VKPipelineCompute(shaderPath + "/compute/transformProjectF.comp.spv"));
        cache.comTransF->setBufferBinding(0, cache.uboCom.get());
        cache.comTransF->setBufferBinding(1, projector.fcwsBuffer.get());
        cache.comTransF->setBufferBinding(2, cache.uvfcsBuffer.get());
        cache.comTransF->setBufferBinding(3, cache.TBuffer.get());
        cache.comTransF->setRunKernel(cache.kernel_, 1, 1, cache.kernel_, 1, 1);
        VK_CHECK_RESULT(cache.comTransF->build());
        cache.impTransF.reset(new LYJ_VK::VKImp(0));
        cache.impTransF->setCmds({ cache.comTransF.get() });

        cache.comTransN.reset(new LYJ_VK::VKPipelineCompute(shaderPath + "/compute/transformN.comp.spv"));
        cache.comTransN->setBufferBinding(0, cache.uboCom.get());
        cache.comTransN->setBufferBinding(1, projector.fnsBuffer.get());
        cache.comTransN->setBufferBinding(2, cache.fncsBuffer.get());
        cache.comTransN->setBufferBinding(3, cache.TBuffer.get());
        cache.comTransN->setRunKernel(cache.kernel_, 1, 1, cache.kernel_, 1, 1);
        VK_CHECK_RESULT(cache.comTransN->build());
        cache.impTransN.reset(new LYJ_VK::VKImp(0));
        cache.impTransN->setCmds({ cache.comTransN.get() });

        std::shared_ptr<LYJ_VK::VKCommandBufferBarrier> cmdBarrierUVZToVertex;
        cmdBarrierUVZToVertex.reset(new LYJ_VK::VKCommandBufferBarrier({ cache.uvPsBuffer->getBuffer(), cache.fncsBuffer->getBuffer() },
            VK_ACCESS_SHADER_WRITE_BIT, VK_ACCESS_VERTEX_ATTRIBUTE_READ_BIT | VK_ACCESS_SHADER_READ_BIT,
            VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, VK_PIPELINE_STAGE_VERTEX_INPUT_BIT | VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT | VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT));
        cache.cmdBars.push_back(cmdBarrierUVZToVertex);
        cache.impTransUVZ.reset(new LYJ_VK::VKImp(0));
        cache.impTransUVZ->setCmds({ cmdBarrierUVZToVertex.get() });

        cache.graphDepth.reset(new LYJ_VK::VKPipelineGraphics(shaderPath + "/texture/depths.vert.spv", shaderPath + "/texture/depths.frag.spv", 1));
        cache.graphDepth->setBufferBinding(0, cache.uboGraph.get());
        cache.graphDepth->setBufferBinding(1, cache.fncsBuffer.get());
        cache.graphDepth->setBufferBinding(2, cache.selectedFaceIdsBuffer.get());
        cache.graphDepth->setBufferBinding(3, projector.fsBuffer.get());
        cache.graphDepth->setBufferBinding(4, cache.pointMaskBuffer.get());
        cache.graphDepth->setVertexBuffer(cache.uvPsBuffer.get(), projector.PSize, classResolver);
        cache.graphDepth->setIndexBuffer(projector.indBuffer.get(), projector.fSize * 3);
        cache.graphDepth->setImage(0, 0, cache.fIdsImgBuffer);
        cache.graphDepth->setDepthImage(cache.depthsImgBuffer);
        VK_CHECK_RESULT(cache.graphDepth->build());
        cache.impDepths.reset(new LYJ_VK::VKImp(0));
        cache.impDepths->setCmds({ cache.graphDepth.get() });

        auto depthImage = cache.graphDepth->getDepthImage();
        depthImage->getImageInfo()->imageLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
        std::shared_ptr<LYJ_VK::VKCommandImageBarrier> cmdDepthToShaderRead;
        cmdDepthToShaderRead.reset(new LYJ_VK::VKCommandImageBarrier({ depthImage->getImage() },
            { depthImage->getSubresource() },
            VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT, VK_ACCESS_SHADER_READ_BIT,
            VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL,
            VK_PIPELINE_STAGE_EARLY_FRAGMENT_TESTS_BIT | VK_PIPELINE_STAGE_LATE_FRAGMENT_TESTS_BIT, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT));
        cache.cmdBars.push_back(cmdDepthToShaderRead);
        cache.impDepthToShaderRead.reset(new LYJ_VK::VKImp(0));
        cache.impDepthToShaderRead->setCmds({ cmdDepthToShaderRead.get() });

        cache.comCheckV.reset(new LYJ_VK::VKPipelineCompute(shaderPath + "/compute/checkV2UVZ.comp.spv"));
        cache.comCheckV->setBufferBinding(0, cache.uboCom.get());
        cache.comCheckV->setBufferBinding(1, cache.uvPsBuffer.get());
        cache.comCheckV->setBufferBinding(2, depthImage.get());
        cache.comCheckV->setBufferBinding(3, cache.PValidsBuffer.get());
        cache.comCheckV->setRunKernel(cache.kernel_, 1, 1, cache.kernel_, 1, 1);
        VK_CHECK_RESULT(cache.comCheckV->build());
        cache.impCheckV.reset(new LYJ_VK::VKImp(0));
        cache.impCheckV->setCmds({ cache.comCheckV.get() });

        cache.comCheckF.reset(new LYJ_VK::VKPipelineCompute(shaderPath + "/compute/checkF2UVZ.comp.spv"));
        cache.comCheckF->setBufferBinding(0, cache.uboCom.get());
        cache.comCheckF->setBufferBinding(1, cache.uvfcsBuffer.get());
        cache.comCheckF->setBufferBinding(2, cache.PValidsBuffer.get());
        cache.comCheckF->setBufferBinding(3, projector.fsBuffer.get());
        cache.comCheckF->setBufferBinding(4, cache.fValidsBuffer.get());
        cache.comCheckF->setBufferBinding(5, cache.pointMaskBuffer.get());
        cache.comCheckF->setRunKernel(cache.kernel_, 1, 1, cache.kernel_, 1, 1);
        VK_CHECK_RESULT(cache.comCheckF->build());
        std::shared_ptr<LYJ_VK::VKCommandBufferBarrier> cmdBarrierCheckF;
        cmdBarrierCheckF.reset(new LYJ_VK::VKCommandBufferBarrier({ cache.uvfcsBuffer->getBuffer(), cache.PValidsBuffer->getBuffer() },
            VK_ACCESS_SHADER_WRITE_BIT, VK_ACCESS_SHADER_READ_BIT,
            VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT));
        cache.cmdBars.push_back(cmdBarrierCheckF);
        cache.impCheckF.reset(new LYJ_VK::VKImp(0));
        cache.impCheckF->setCmds({ cmdBarrierCheckF.get(), cache.comCheckF.get() });

        cache.comCheckSelectedV.reset(new LYJ_VK::VKPipelineCompute(shaderPath + "/compute/checkSelectedV2UVZ.comp.spv"));
        cache.comCheckSelectedV->setBufferBinding(0, cache.uboCom.get());
        cache.comCheckSelectedV->setBufferBinding(1, cache.uvPsBuffer.get());
        cache.comCheckSelectedV->setBufferBinding(2, depthImage.get());
        cache.comCheckSelectedV->setBufferBinding(3, cache.PValidsBuffer.get());
        cache.comCheckSelectedV->setBufferBinding(4, projector.fsBuffer.get());
        cache.comCheckSelectedV->setBufferBinding(5, cache.selectedFaceIdsBuffer.get());
        cache.comCheckSelectedV->setBufferBinding(6, cache.selectedPointIdsBuffer.get());
        cache.comCheckSelectedV->setRunKernel(cache.kernel_, 1, 1, cache.kernel_, 1, 1);
        VK_CHECK_RESULT(cache.comCheckSelectedV->build());
        cache.impCheckSelectedV.reset(new LYJ_VK::VKImp(0));
        cache.impCheckSelectedV->setCmds({ cache.comCheckSelectedV.get() });

        cache.comCheckSelectedF.reset(new LYJ_VK::VKPipelineCompute(shaderPath + "/compute/checkSelectedF2UVZ.comp.spv"));
        cache.comCheckSelectedF->setBufferBinding(0, cache.uboCom.get());
        cache.comCheckSelectedF->setBufferBinding(1, cache.uvfcsBuffer.get());
        cache.comCheckSelectedF->setBufferBinding(2, cache.PValidsBuffer.get());
        cache.comCheckSelectedF->setBufferBinding(3, projector.fsBuffer.get());
        cache.comCheckSelectedF->setBufferBinding(4, cache.fValidsBuffer.get());
        cache.comCheckSelectedF->setBufferBinding(5, cache.selectedFaceIdsBuffer.get());
        cache.comCheckSelectedF->setBufferBinding(6, cache.pointMaskBuffer.get());
        cache.comCheckSelectedF->setRunKernel(cache.kernel_, 1, 1, cache.kernel_, 1, 1);
        VK_CHECK_RESULT(cache.comCheckSelectedF->build());
        cache.impCheckSelectedF.reset(new LYJ_VK::VKImp(0));
        cache.impCheckSelectedF->setCmds({ cmdBarrierCheckF.get(), cache.comCheckSelectedF.get() });

        cache.impProjectFull.reset(new LYJ_VK::VKImp(0));
        cache.impProjectFull->setCmds({
            cache.comTransV.get(),
            cache.comTransN.get(),
            cache.comTransF.get(),
            cmdBarrierUVZToVertex.get(),
            cache.graphDepth.get(),
            cmdDepthToShaderRead.get(),
            cache.comCheckV.get(),
            cmdBarrierCheckF.get(), cache.comCheckF.get(),
            });

        cache.built_ = true;
    }

    bool prepareSelectedFaces(ProjectorVK& projector, ProjectorCacheVK& cache, std::vector<uint32_t>* faceIds)
    {
        if (faceIds == nullptr)
            return false;

        cache.selectedFaceIds_.clear();
        cache.selectedIndices_.clear();
        // 线程内复用临时缓冲，避免每次 project() 都重新分配
        static thread_local std::vector<char> used;
        static thread_local std::vector<uint32_t> faceUpload;
        static thread_local std::vector<uint32_t> indexUpload;
        used.assign(projector.fSize, 0);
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

        const size_t paddedFaceCount = std::max<size_t>(16, ((cache.selectedFaceIds_.size() + 15) / 16) * 16);
        const size_t paddedIndexCount = std::max<size_t>(16, ((cache.selectedIndices_.size() + 15) / 16) * 16);
        faceUpload.assign(paddedFaceCount, 0);
        indexUpload.assign(paddedIndexCount, 0);
        std::copy(cache.selectedFaceIds_.begin(), cache.selectedFaceIds_.end(), faceUpload.begin());
        std::copy(cache.selectedIndices_.begin(), cache.selectedIndices_.end(), indexUpload.begin());

        LYJ_VK::VKFence uploadFence;
        cache.selectedFaceIdsBuffer->upload(faceUpload.size() * sizeof(uint32_t), faceUpload.data(), cache.queue, uploadFence.ptr());
        uploadFence.wait();
        uploadFence.reset();
        cache.selectedIndBuffer->upload(indexUpload.size() * sizeof(uint32_t), indexUpload.data(), cache.graphicQueue, uploadFence.ptr());
        uploadFence.wait();
        uploadFence.reset();

        cache.graphDepth->setIndexBuffer(cache.selectedIndBuffer.get(), cache.selectedIndexCount);
        return true;
    }

    bool prepareSelectedPoints(ProjectorVK& projector, ProjectorCacheVK& cache, std::vector<uint32_t>* pointIds)
    {
        if (pointIds == nullptr)
            return false;

        cache.selectedPointIds_.clear();
        cache.pointMask_.assign(projector.PSize, 0);
        static thread_local std::vector<char> used;
        used.assign(projector.PSize, 0);
        cache.selectedPointIds_.reserve(std::min<size_t>(pointIds->size(), projector.PSize));

        for (uint32_t pid : *pointIds) {
            if (pid >= projector.PSize || used[pid])
                continue;
            used[pid] = 1;
            cache.selectedPointIds_.push_back(pid);
            cache.pointMask_[pid] = 1;
        }

        cache.uboComCPU_.usePointIds = 1;
        cache.uboComCPU_.projectPSize = static_cast<uint32_t>(cache.selectedPointIds_.size());
        cache.uboComCPU_.projectPStep = (cache.uboComCPU_.projectPSize + cache.kernel_ - 1) / cache.kernel_;

        const size_t paddedPointCount = std::max<size_t>(16, ((cache.selectedPointIds_.size() + 15) / 16) * 16);
        static thread_local std::vector<uint32_t> pointUpload;
        pointUpload.assign(paddedPointCount, 0);
        std::copy(cache.selectedPointIds_.begin(), cache.selectedPointIds_.end(), pointUpload.begin());

        LYJ_VK::VKFence uploadFence;
        cache.selectedPointIdsBuffer->upload(pointUpload.size() * sizeof(uint32_t), pointUpload.data(), cache.queue, uploadFence.ptr());
        uploadFence.wait();
        uploadFence.reset();
        cache.pointMaskBuffer->upload(cache.pointMaskBufferSize, cache.pointMask_.data(), cache.queue, uploadFence.ptr());
        uploadFence.wait();
        uploadFence.reset();
        return true;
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
    kernel_ = 1024;

    auto* lyjVK = GetLYJVKInstance();
    queue = lyjVK->getComputeQueue(queueIndex_);
    graphicQueue = lyjVK->getGraphicQueue(queueIndex_);
    if (queue == VK_NULL_HANDLE)
        queue = lyjVK->getComputeQueue(0);
    if (graphicQueue == VK_NULL_HANDLE)
        graphicQueue = lyjVK->getGraphicQueue(0);
    fence_.reset(new LYJ_VK::VKFence());

    PBufferSize = PSize_ * 3 * sizeof(float);
    fBufferSize = fSize_ * 3 * sizeof(uint32_t);
    fIdsBufferSize = w_ * h_ * sizeof(uint32_t);
    PValidsBufferSize = PSize_ * sizeof(uint32_t);
    fValidsBufferSize = fSize_ * sizeof(uint32_t);
    selectedFaceIdsBufferSize = std::max<uint32_t>(16, ((fSize_ + 15) / 16) * 16) * sizeof(uint32_t);
    selectedPointIdsBufferSize = std::max<uint32_t>(16, ((PSize_ + 15) / 16) * 16) * sizeof(uint32_t);
    pointMaskBufferSize = PSize_ * sizeof(uint32_t);
    selectedIndBufferSize = std::max<uint32_t>(16, (((fSize_ * 3) + 15) / 16) * 16) * sizeof(uint32_t);
    selectedIndexCount = 0;

    fIds_.assign(w_ * h_, UINT_MAX);
    depths_.assign(w_ * h_, FLT_MAX);
    PValids_.assign(PSize_, 0);
    fValids_.assign(fSize_, 0);
    selectedFaceIds_.clear();
    selectedIndices_.clear();
    selectedPointIds_.clear();
    pointMask_.assign(PSize_, 0);

    TBuffer.reset(new LYJ_VK::VKBufferCompute());
    TBuffer->resize(12 * sizeof(float));
    uboCom.reset(new LYJ_VK::VKBufferUniform());
    uboGraph.reset(new LYJ_VK::VKBufferUniform());

    uvPsBuffer.reset(new LYJ_VK::VKBufferCompute());
    uvPsBuffer->resize(PBufferSize);
    fncsBuffer.reset(new LYJ_VK::VKBufferCompute());
    fncsBuffer->resize(fBufferSize);
    uvfcsBuffer.reset(new LYJ_VK::VKBufferCompute());
    uvfcsBuffer->resize(fBufferSize);

    PValidsBuffer.reset(new LYJ_VK::VKBufferCompute());
    PValidsBuffer->resize(PValidsBufferSize);
    fValidsBuffer.reset(new LYJ_VK::VKBufferCompute());
    fValidsBuffer->resize(fValidsBufferSize);
    selectedFaceIdsBuffer.reset(new LYJ_VK::VKBufferCompute());
    selectedFaceIdsBuffer->resize(selectedFaceIdsBufferSize);
    selectedPointIdsBuffer.reset(new LYJ_VK::VKBufferCompute());
    selectedPointIdsBuffer->resize(selectedPointIdsBufferSize);
    pointMaskBuffer.reset(new LYJ_VK::VKBufferCompute());
    pointMaskBuffer->resize(pointMaskBufferSize);
    selectedIndBuffer.reset(new LYJ_VK::VKBufferIndex());
    selectedIndBuffer->resize(selectedIndBufferSize);
    fIdsImgBuffer.reset(new LYJ_VK::VKBufferColorImage(w_, h_, 1, 4, LYJ_VK::VKBufferImage::IMAGEVALUETYPE::UINT32));
    depthsImgBuffer.reset(new LYJ_VK::VKBufferDepthImage(w_, h_));
    built_ = false;
}

void ProjectorCacheVK::release()
{
    if (depthsImgBuffer) depthsImgBuffer->releaseBufferCopy();
    if (fIdsImgBuffer) fIdsImgBuffer->releaseBufferCopy();
    if (PValidsBuffer) PValidsBuffer->releaseBufferCopy();
    if (fValidsBuffer) fValidsBuffer->releaseBufferCopy();
    if (selectedFaceIdsBuffer) selectedFaceIdsBuffer->releaseBufferCopy();
    if (selectedPointIdsBuffer) selectedPointIdsBuffer->releaseBufferCopy();
    if (pointMaskBuffer) pointMaskBuffer->releaseBufferCopy();
    if (selectedIndBuffer) selectedIndBuffer->releaseBufferCopy();

    cmdBars.clear();

    destroyPtr(impTransV);
    destroyPtr(impTransF);
    destroyPtr(impTransN);
    destroyPtr(impTransUVZ);
    destroyPtr(impDepths);
    destroyPtr(impDepthToShaderRead);
    destroyPtr(impCheckV);
    destroyPtr(impCheckF);
    destroyPtr(impCheckSelectedV);
    destroyPtr(impCheckSelectedF);
    destroyPtr(impProjectFull);

    destroyPtr(comTransV);
    destroyPtr(comTransF);
    destroyPtr(comTransN);
    destroyPtr(graphDepth);
    destroyPtr(comCheckV);
    destroyPtr(comCheckF);
    destroyPtr(comCheckSelectedV);
    destroyPtr(comCheckSelectedF);

    destroyPtr(TBuffer);
    destroyPtr(uboCom);
    destroyPtr(uboGraph);
    destroyPtr(uvPsBuffer);
    destroyPtr(fncsBuffer);
    destroyPtr(uvfcsBuffer);
    destroyPtr(PValidsBuffer);
    destroyPtr(fValidsBuffer);
    destroyPtr(selectedFaceIdsBuffer);
    destroyPtr(selectedPointIdsBuffer);
    destroyPtr(pointMaskBuffer);
    destroyPtr(selectedIndBuffer);
    destroyPtr(fIdsImgBuffer);
    destroyPtr(depthsImgBuffer);

    fence_.reset();
    built_ = false;
}

bool ProjectorVK::create(const float* Pws, const unsigned int _PSize,
    const float* centers, const float* fNormals, const unsigned int* faces, const unsigned int _fSize,
    float* camParams, const int w, const int h, CameraModel cameraModel)
{
    if (Pws == nullptr || centers == nullptr || fNormals == nullptr || faces == nullptr ||
        camParams == nullptr || _PSize == 0 || _fSize == 0 || w <= 0 || h <= 0)
        return false;

    lyjVK = GetLYJVKInstance();
    if (!lyjVK->isInited())
    {
        if (lyjVK->init(false, nullptr, false) != VK_SUCCESS)
        {
            std::cout << "init vulkan fail!" << std::endl;
            return false;
        }
    }
    // 重复 create 时先释放上一份资源，否则会泄漏 GPU 内存
    release();

    PSize = _PSize;
    fSize = _fSize;
    w_ = w;
    h_ = h;

    uboComCPU_.vSize = PSize;
    uboComCPU_.fSize = fSize;
    uboComCPU_.w = w;
    uboComCPU_.h = h;
    uboComCPU_.vStep = (PSize + 1023) / kernel_;
    uboComCPU_.fStep = (fSize + 1023) / kernel_;
    uboComCPU_.fx = camParams[0];
    uboComCPU_.fy = camParams[1];
    uboComCPU_.cx = camParams[2];
    uboComCPU_.cy = camParams[3];
    uboComCPU_.cameraModel = static_cast<uint32_t>(cameraModel);
    uboComCPU_.padding0 = 0;
    uboComCPU_.padding1 = 0;
    if (cameraModel == CameraModel::Fisheye) {
        uboComCPU_.distortion[0] = camParams[4];
        uboComCPU_.distortion[1] = camParams[5];
        uboComCPU_.distortion[2] = camParams[6];
        uboComCPU_.distortion[3] = camParams[7];
    }
    else {
        uboComCPU_.distortion[0] = 0.0f;
        uboComCPU_.distortion[1] = 0.0f;
        uboComCPU_.distortion[2] = 0.0f;
        uboComCPU_.distortion[3] = 0.0f;
    }
    uboComCPU_.detd = 0.1f;
    uboComCPU_.maxD = 30.0f;
    uboComCPU_.minD = 0.1f;
    uboComCPU_.csTh = 0.0f;
    uboComCPU_.dStep = (w * h) / kernel_;
    uboComCPU_.projectFSize = fSize;
    uboComCPU_.projectFStep = (fSize + 1023) / kernel_;
    uboComCPU_.useFaceIds = 0;
    uboComCPU_.projectPSize = PSize;
    uboComCPU_.projectPStep = (PSize + 1023) / kernel_;
    uboComCPU_.usePointIds = 0;

    uboGraphCPU_.halfW = w / 2.0f;
    uboGraphCPU_.halfH = h / 2.0f;
    uboGraphCPU_.maxD = uboComCPU_.maxD;
    uboGraphCPU_.csTh = uboComCPU_.csTh;
    uboGraphCPU_.useFaceIds = 0;
    uboGraphCPU_.usePointIds = 0;
    uboGraphCPU_.padding1 = 0;
    uboGraphCPU_.padding2 = 0;

    PBufferSize = uboComCPU_.vSize * 3 * sizeof(float);
    fBufferSize = uboComCPU_.fSize * 3 * sizeof(uint32_t);
    faces_.assign(faces, faces + static_cast<size_t>(fSize) * 3);
    fence_.reset(new LYJ_VK::VKFence());
    auto& fence = *fence_;
    queue = lyjVK->getComputeQueue(0);
    graphicQueue = lyjVK->getGraphicQueue(0);
    if (queue == VK_NULL_HANDLE || graphicQueue == VK_NULL_HANDLE)
    {
        std::cout << "no compute/graphics queue available for projector!" << std::endl;
        return false;
    }

    PwsBuffer.reset(new LYJ_VK::VKBufferCompute());
    PwsBuffer->upload(PBufferSize, (void*)Pws, queue, fence.ptr());
    fence.wait();
    fence.reset();
    fsBuffer.reset(new LYJ_VK::VKBufferCompute());
    fsBuffer->upload(fBufferSize, (void*)faces, queue, fence.ptr());
    fence.wait();
    fence.reset();
    fcwsBuffer.reset(new LYJ_VK::VKBufferCompute());
    fcwsBuffer->upload(fBufferSize, (void*)centers, queue, fence.ptr());
    fence.wait();
    fence.reset();
    fnsBuffer.reset(new LYJ_VK::VKBufferCompute());
    fnsBuffer->upload(fBufferSize, (void*)fNormals, queue, fence.ptr());
    fence.wait();
    fence.reset();
    indBuffer.reset(new LYJ_VK::VKBufferIndex());
    indBuffer->upload(fBufferSize, (void*)faces, graphicQueue, fence.ptr());
    fence.wait();
    fence.reset();

    PwsBuffer->releaseBufferCopy();
    fsBuffer->releaseBufferCopy();
    fcwsBuffer->releaseBufferCopy();
    fnsBuffer->releaseBufferCopy();
    indBuffer->releaseBufferCopy();
    return true;
}

uint32_t ProjectorVK::getQueueCount() const
{
    return getAvailableProjectorQueueCount();
}

void ProjectorVK::project(ProjectorCacheVK& cache, float* Tcw, float* depths, unsigned int* fIds,
    char* allVisiblePIds, char* allVisibleFIds, float minD, float maxD, float csTh, float detDTh,
    std::vector<uint32_t>* faceIds, std::vector<uint32_t>* pointIds)
{
    LYJ_PROFILE_SCOPE("project total");
    if (cache.queue == VK_NULL_HANDLE || cache.graphicQueue == VK_NULL_HANDLE || !cache.fence_)
        return;
    if (!cache.built_)
        buildProjectorCache(*this, cache);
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
        cache.graphDepth->setIndexBuffer(indBuffer.get(), fSize * 3);
    }
    if (!usePointIds) {
        cache.uboComCPU_.usePointIds = 0;
        cache.uboComCPU_.projectPSize = PSize;
        cache.uboComCPU_.projectPStep = (PSize + cache.kernel_ - 1) / cache.kernel_;
    }
    cache.uboGraphCPU_.maxD = maxD;
    cache.uboGraphCPU_.csTh = csTh;
    cache.uboGraphCPU_.useFaceIds = useFaceIds ? 1 : 0;
    cache.uboGraphCPU_.usePointIds = usePointIds ? 1 : 0;

    {
        LYJ_PROFILE_SCOPE("upload/reset");
        cache.TBuffer->upload(12 * sizeof(float), Tcw, cache.queue);
        cache.uboCom->upload(sizeof(LYJ_VK::UBOProjectCompute), &cache.uboComCPU_, cache.queue);
        cache.uboGraph->upload(sizeof(LYJ_VK::UBOProjectGraph), &cache.uboGraphCPU_, cache.queue);
        cache.PValidsBuffer->resetData(cache.PValidsBufferSize, cache.queue);
        cache.fValidsBuffer->resetData(cache.fValidsBufferSize, cache.queue, fence.ptr());
        fence.wait();
        fence.reset();
    }

    if (!useFaceIds && !usePointIds && cache.queue == cache.graphicQueue) {
        LYJ_PROFILE_SCOPE("gpu full");
        cache.impProjectFull->run(cache.queue, fence.ptr());
        fence.wait();
        fence.reset();
    }
    else {
        {
            LYJ_PROFILE_SCOPE("gpu transform");
            cache.impTransV->run(cache.queue);
            cache.impTransN->run(cache.queue);
            cache.impTransF->run(cache.queue, fence.ptr());
            fence.wait();
            fence.reset();
        }
        {
            LYJ_PROFILE_SCOPE("gpu uv vertex barrier");
            cache.impTransUVZ->run(cache.queue, fence.ptr());
            fence.wait();
            fence.reset();
        }
        {
            LYJ_PROFILE_SCOPE("gpu depth draw");
            if (useFaceIds) {
                LYJ_VK::VKImp impSelectedDepth(0);
                impSelectedDepth.setCmds({ cache.graphDepth.get() });
				impSelectedDepth.runAndWait(cache.queue, fence.ptr());
            }
            else {
                cache.impDepths->run(cache.queue, fence.ptr());
            }
            fence.wait();
            fence.reset();
        }
        {
            LYJ_PROFILE_SCOPE("gpu depth shader read");
            cache.impDepthToShaderRead->run(cache.queue, fence.ptr());
            fence.wait();
            fence.reset();
        }
        {
            LYJ_PROFILE_SCOPE("gpu check");
            if (useFaceIds || usePointIds) {
                cache.impCheckSelectedV->run(cache.queue);
                cache.impCheckSelectedF->run(cache.queue, fence.ptr());
            }
            else {
                cache.impCheckV->run(cache.queue);
                cache.impCheckF->run(cache.queue, fence.ptr());
            }
            fence.wait();
            fence.reset();
        }
    }

    void* datad = nullptr;
    void* dataf = nullptr;
    void* pvalidPtr = nullptr;
    void* fvalidPtr = nullptr;
    {
        LYJ_PROFILE_SCOPE("download submit/wait");
        LYJ_VK::VKFence graphicFence;
        if (depths)
            datad = cache.depthsImgBuffer->download(cache.uboComCPU_.w * cache.uboComCPU_.h * sizeof(float), cache.graphicQueue, fIds ? nullptr : graphicFence.ptr());
        if (fIds)
            dataf = cache.fIdsImgBuffer->download(cache.fIdsBufferSize, cache.graphicQueue, graphicFence.ptr());
        if (allVisiblePIds)
            pvalidPtr = cache.PValidsBuffer->download(cache.PValidsBufferSize, cache.queue, allVisibleFIds ? nullptr : fence.ptr());
        if (allVisibleFIds)
            fvalidPtr = cache.fValidsBuffer->download(cache.fValidsBufferSize, cache.queue, fence.ptr());
        if (datad || dataf)
            graphicFence.wait();
        if (pvalidPtr || fvalidPtr) {
            fence.wait();
            fence.reset();
        }
        if (datad)
            cache.depthsImgBuffer->invalidateBufferCopy(cache.uboComCPU_.w * cache.uboComCPU_.h * sizeof(float));
        if (dataf)
            cache.fIdsImgBuffer->invalidateBufferCopy();
        if (pvalidPtr)
            cache.PValidsBuffer->invalidateBufferCopy();
        if (fvalidPtr)
            cache.fValidsBuffer->invalidateBufferCopy();
    }
    {
        LYJ_PROFILE_SCOPE("download memcpy");
        if (datad)
            memcpy(cache.depths_.data(), datad, cache.uboComCPU_.w * cache.uboComCPU_.h * sizeof(float));
        if (dataf)
            memcpy(cache.fIds_.data(), dataf, cache.fIdsBufferSize);
        if (pvalidPtr)
            memcpy(cache.PValids_.data(), pvalidPtr, cache.PValidsBufferSize);
        if (fvalidPtr)
            memcpy(cache.fValids_.data(), fvalidPtr, cache.fValidsBufferSize);
    }

    if (!depths && !fIds && !allVisiblePIds && !allVisibleFIds)
        return;

    const uint32_t sss = cache.uboComCPU_.w * cache.uboComCPU_.h;
    auto copyOutputs = [&](uint64_t s, uint64_t e) {
        for (uint64_t i = s; i < e && i < sss; ++i) {
            if (depths) {
                if (cache.depths_[i] == FLT_MAX || cache.depths_[i] == 0 || cache.depths_[i] == 1)
                    depths[i] = FLT_MAX;
                else
                    depths[i] = cache.depths_[i] * cache.uboComCPU_.maxD;
            }
            if (fIds) {
                if (cache.fIds_[i] == UINT_MAX || cache.fIds_[i] == 0)
                    fIds[i] = UINT_MAX;
                else if (useFaceIds) {
                    const uint32_t selectedId = cache.fIds_[i] - 1;
                    if (selectedId < cache.selectedFaceIds_.size())
                        fIds[i] = cache.selectedFaceIds_[selectedId];
                    else
                        fIds[i] = UINT_MAX;
                }
                else
                    fIds[i] = cache.fIds_[i] - 1;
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

    uint64_t maxSize = 0;
    if (depths || fIds)
        maxSize = std::max<uint64_t>(maxSize, sss);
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
    destroyPtr(fcwsBuffer);
    destroyPtr(fnsBuffer);
    destroyPtr(indBuffer);
    fence_.reset();
}

NSP_VULKAN_LYJ_END
