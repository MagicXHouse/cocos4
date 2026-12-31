/****************************************************************************
 Copyright (c) 2020-2023 Xiamen Yaji Software Co., Ltd.

 http://www.cocos.com

 Permission is hereby granted, free of charge, to any person obtaining a copy
 of this software and associated documentation files (the "Software"), to deal
 in the Software without restriction, including without limitation the rights to
 use, copy, modify, merge, publish, distribute, sublicense, and/or sell copies
 of the Software, and to permit persons to whom the Software is furnished to do so,
 subject to the following conditions:

 The above copyright notice and this permission notice shall be included in
 all copies or substantial portions of the Software.

 THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND, EXPRESS OR
 IMPLIED, INCLUDING BUT NOT LIMITED TO THE WARRANTIES OF MERCHANTABILITY,
 FITNESS FOR A PARTICULAR PURPOSE AND NONINFRINGEMENT. IN NO EVENT SHALL THE
 AUTHORS OR COPYRIGHT HOLDERS BE LIABLE FOR ANY CLAIM, DAMAGES OR OTHER
 LIABILITY, WHETHER IN AN ACTION OF CONTRACT, TORT OR OTHERWISE, ARISING FROM,
 OUT OF OR IN CONNECTION WITH THE SOFTWARE OR THE USE OR OTHER DEALINGS IN
 THE SOFTWARE.
****************************************************************************/

#pragma once

#include "VKStd.h"
#include "gfx-base/GFXDescriptorSet.h"
#include "gfx-vulkan/VKGPUObjects.h"

namespace cc {
namespace gfx {

struct CCVKGPUDescriptorSet;

class CC_VULKAN_API CCVKDescriptorSet final : public DescriptorSet {
public:
    CCVKDescriptorSet();
    ~CCVKDescriptorSet() override;

    void update() override;
    void forceUpdate() override;
#if CC_S3_DIRECT_CLIENT
    bool cameraBindingsCurrent() const noexcept {
        if (_isDirty || !_layout || !_gpuDescriptorSet || !_gpuDescriptorSet->gpuLayout) return false;
        const auto &bindings = _gpuDescriptorSet->gpuDescriptors;
        if (bindings.size() != _buffers.size() || bindings.size() != _textures.size() ||
            bindings.size() != _samplers.size()) return false;
        // CPU binding pointers are non-owning. Do not dereference them.
        for (size_t i = 0; i < bindings.size(); ++i) {
            const auto &gpu = bindings[i];
            if (!!_buffers[i].ptr != !!gpu.gpuBufferView || !!_textures[i].ptr != !!gpu.gpuTextureView ||
                !!_samplers[i].ptr != !!gpu.gpuSampler) return false;
        }
        return true;
    }
#endif

    inline CCVKGPUDescriptorSet *gpuDescriptorSet() const { return _gpuDescriptorSet; }

protected:
    void doInit(const DescriptorSetInfo &info) override;
    void doDestroy() override;

    IntrusivePtr<CCVKGPUDescriptorSet> _gpuDescriptorSet;
};

} // namespace gfx
} // namespace cc
