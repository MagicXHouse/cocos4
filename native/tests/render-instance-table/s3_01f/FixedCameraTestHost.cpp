// Test-only translation unit. Link in place of NativeExecutor.cpp, with
// S3_TEST_FIXED_CAMERA_HOST also defined for s3_01e/StaticTests.cpp.
// Only the synchronous fixture owns the graph, camera, scene and resources.
// There is no script execution or asynchronous mutation during dispatch.
#include "cocos/renderer/pipeline/custom/NativeExecutor.cpp"

#if defined(S3_TEST_FIXED_CAMERA_HOST) && CC_USE_RENDER_INSTANCE_TABLE && defined(CC_SERVER_MODE)
namespace cc::render {
bool dispatchFixtureGraph(NativePipeline &ppl, const scene::RenderScene &scene,
                          const scene::Camera &camera, uint32_t passes) {
    if (FixedCameraSource::pending) return false;
    const FixedCameraSource source{ppl, scene, camera, passes};
    struct ClearPending {
        ~ClearPending() { FixedCameraSource::pending = nullptr; }
    } cleanup;
    FixedCameraSource::pending = &source;
    ppl.executeRenderGraph(ppl.renderGraph);
    return !FixedCameraSource::pending &&
           !CameraAdmission::claim(ppl, ppl.renderGraph, ppl.nativeContext.sceneCulling);
}
} // namespace cc::render
#endif
