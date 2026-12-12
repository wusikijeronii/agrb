#include <acul/io/fs/file.hpp>
#include <acul/memory/shared_ptr.hpp>
#include <acul/utility.hpp>
#include <agrb/pipeline.hpp>

namespace agrb
{
    graphics_config &graphics_config::load_defaults()
    {
        input_assembly_info.setTopology(vk::PrimitiveTopology::eTriangleList).setPrimitiveRestartEnable(false);
        viewport_info.setViewportCount(1).setScissorCount(1);
        rasterization_info.setDepthClampEnable(false)
            .setRasterizerDiscardEnable(false)
            .setPolygonMode(vk::PolygonMode::eFill)
            .setLineWidth(1.0f)
            .setCullMode(vk::CullModeFlagBits::eNone)
            .setFrontFace(vk::FrontFace::eClockwise)
            .setDepthBiasEnable(false);
        color_blend_attachment
            .setColorWriteMask(vk::ColorComponentFlagBits::eR | // Red
                               vk::ColorComponentFlagBits::eG | // Green
                               vk::ColorComponentFlagBits::eB | // Blue
                               vk::ColorComponentFlagBits::eA)  // Alpha
            .setBlendEnable(false);
        color_blend_info.setLogicOpEnable(false).setAttachmentCount(1).setPAttachments(&color_blend_attachment);
        depth_stencil_info.setDepthTestEnable(true)
            .setDepthWriteEnable(true)
            .setDepthCompareOp(vk::CompareOp::eLess)
            .setDepthBoundsTestEnable(false);
        dynamic_state_enables = {vk::DynamicState::eViewport, vk::DynamicState::eScissor};
        dynamic_state_info.setPDynamicStates(dynamic_state_enables.data())
            .setDynamicStateCount(dynamic_state_enables.size())
            .setFlags(vk::PipelineDynamicStateCreateFlags());
        return *this;
    }

    graphics_config &graphics_config::enable_alpha_blending()
    {
        color_blend_attachment.setBlendEnable(true)
            .setColorWriteMask(vk::ColorComponentFlagBits::eR | vk::ColorComponentFlagBits::eG |
                               vk::ColorComponentFlagBits::eB | vk::ColorComponentFlagBits::eA)
            .setSrcColorBlendFactor(vk::BlendFactor::eSrcAlpha)
            .setDstColorBlendFactor(vk::BlendFactor::eOneMinusSrcAlpha)
            .setColorBlendOp(vk::BlendOp::eAdd)
            .setSrcAlphaBlendFactor(vk::BlendFactor::eSrcAlpha)
            .setDstAlphaBlendFactor(vk::BlendFactor::eOneMinusSrcAlpha)
            .setAlphaBlendOp(vk::BlendOp::eAdd);
        return *this;
    }

    bool shader_module::load(device &device)
    {
        vk::ShaderModuleCreateInfo create_info;
        create_info.setCodeSize(data->code.size()).setPCode(reinterpret_cast<const u32 *>(data->code.data()));
        auto res = device.vk_device.createShaderModule(&create_info, nullptr, &module, device.loader);
        if (res != vk::Result::eSuccess) return false;
        return true;
    }

    void prepare_base_graphics_pipeline(pipeline_batch<vk::GraphicsPipelineCreateInfo>::artifact &artifact,
                                        vk::ShaderModule *shaders, device &device)
    {
        artifact.config.shader_stages.emplace_back();
        artifact.config.shader_stages.back()
            .setStage(vk::ShaderStageFlagBits::eVertex)
            .setModule(shaders[0])
            .setPName("main");
        artifact.config.shader_stages.emplace_back();
        artifact.config.shader_stages.back()
            .setStage(vk::ShaderStageFlagBits::eFragment)
            .setModule(shaders[1])
            .setPName("main");
        artifact.config.viewport_info.setViewportCount(1).setPViewports(nullptr).setScissorCount(1).setPScissors(
            nullptr);
        artifact.create_info.setStageCount(2)
            .setPStages(artifact.config.shader_stages.data())
            .setPVertexInputState(&artifact.config.vertex_input_info)
            .setPInputAssemblyState(&artifact.config.input_assembly_info)
            .setPViewportState(&artifact.config.viewport_info)
            .setPRasterizationState(&artifact.config.rasterization_info)
            .setPMultisampleState(&artifact.config.multisample_info)
            .setPColorBlendState(&artifact.config.color_blend_info)
            .setPDepthStencilState(&artifact.config.depth_stencil_info)
            .setPDynamicState(&artifact.config.dynamic_state_info)
            .setLayout(artifact.config.pipeline_layout)
            .setRenderPass(artifact.config.render_pass)
            .setSubpass(artifact.config.subpass)
            .setBasePipelineIndex(-1)
            .setBasePipelineHandle(nullptr);
    }

    AGRB_EXPORT void
    configure_compute_pipeline_artifact(pipeline_batch<vk::ComputePipelineCreateInfo>::artifact &artifact,
                                        vk::PipelineLayout &layout, agrb::device &device,
                                        const vk::ShaderModule &shader)
    {
        artifact.config.pipeline_layout = layout;
        artifact.config.shader_stages.emplace_back();
        artifact.config.shader_stages.back()
            .setStage(vk::ShaderStageFlagBits::eCompute)
            .setModule(shader)
            .setPName("main");
        artifact.create_info.setStage(artifact.config.shader_stages.back())
            .setBasePipelineIndex(-1)
            .setBasePipelineHandle(nullptr)
            .setLayout(artifact.config.pipeline_layout);
    }

    acul::op_result shader_cache::load_shader_library(const acul::path &library_path)
    {
        const auto key = library_path.str();
        if (_libraries.contains(key)) return acul::make_op_success();

        auto file = acul::make_shared<umbf::read_descriptor>();
        ACUL_TRY(umbf::create_read_descriptor(key, *file));
        if (!file->file) return acul::make_op_error(ACUL_OP_NULLPTR);
        if (file->file->type_sign != umbf::sign_block::format::raw) return acul::make_op_error(ACUL_OP_ERROR_GENERIC);
        for (auto block = file->begin(); block != file->end(); ++block)
        {
            if (block->signature != AGRB_SIGN_ID_SHADER) continue;
            auto value = umbf::get_block(block);
            acul::shared_ptr<agrb::shader_block> shader;
            if (value)
                shader =
                    acul::make_shared<agrb::shader_block>(acul::move(*static_cast<agrb::shader_block *>(value.get())));
            if (shader) _shaders[shader->id].data = acul::move(shader);
        }
        _libraries.emplace(key, acul::move(file));
        return acul::make_op_success();
    }

    acul::op_result shader_cache::get_shader(u64 id, vk::ShaderModule &out, device &device,
                                             const acul::path &library_path)
    {
        auto it = _shaders.find(id);
        if (it == _shaders.end())
        {
            ACUL_TRY(load_shader_library(library_path));
            it = _shaders.find(id);
            if (it == _shaders.end()) return {AGRB_OP_ID_NOT_FOUND, AGRB_OP_DOMAIN};
        }
        if (!it->second.data) return acul::make_op_error(ACUL_OP_NULLPTR);

        auto &shader = it->second;
        if (!shader.module && !shader.load(device)) return {AGRB_OP_GPU_RESOURCE_FAILED, AGRB_OP_DOMAIN};
        out = shader.module;
        return acul::make_op_success();
    }

    void shader_cache::reset(device &device)
    {
        for (auto &item : _shaders)
            if (item.second.module) item.second.destroy(device);
        _shaders.clear();
        _libraries.clear();
    }

    namespace streams
    {
        void write_shader(acul::bin_stream &stream, umbf::block *block)
        {
            auto *shader = (shader_block *)block;
            u64 code_size = static_cast<u64>(shader->code.size());
            stream.write(shader->id).write<u64>(code_size).write(shader->code.data(), shader->code.size());
        }

        umbf::block *read_shader(acul::bin_stream &stream)
        {
            shader_block *block = acul::alloc<shader_block>();
            u64 code_size = 0;
            stream.read(block->id).read(code_size);
            block->code.resize(code_size);
            stream.read(block->code.data(), code_size);
            return block;
        }

        const umbf::registry::block_stream shader{read_shader, write_shader};
    } // namespace streams
} // namespace agrb
