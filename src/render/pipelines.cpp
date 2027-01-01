#include "pipelines.h"

#include "core/mesher.h"
#include "core/ui.h"
#include "vk_check.h"

namespace {

const uint32_t kVoxelVert[] =
#include "voxel.vert.inc"
    ;
const uint32_t kVoxelFrag[] =
#include "voxel.frag.inc"
    ;
const uint32_t kUiVert[] =
#include "ui.vert.inc"
    ;
const uint32_t kUiFrag[] =
#include "ui.frag.inc"
    ;

VkShaderModule createShader(VkDevice device, const uint32_t* code, size_t bytes) {
    VkShaderModuleCreateInfo ci{VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO};
    ci.codeSize = bytes;
    ci.pCode = code;
    VkShaderModule m;
    VK_CHECK(vkCreateShaderModule(device, &ci, nullptr, &m));
    return m;
}

}  // namespace

void Pipelines::createLayouts(VkDevice device, VkDescriptorSetLayout textureLayout) {
    VkPushConstantRange vr{VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT, 0, sizeof(VoxelPush)};
    VkPipelineLayoutCreateInfo pli{VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO};
    pli.setLayoutCount = 1;
    pli.pSetLayouts = &textureLayout;
    pli.pushConstantRangeCount = 1;
    pli.pPushConstantRanges = &vr;
    VK_CHECK(vkCreatePipelineLayout(device, &pli, nullptr, &voxelLayout));
    VkPushConstantRange ur{VK_SHADER_STAGE_VERTEX_BIT, 0, sizeof(UiPush)};
    VkPipelineLayoutCreateInfo uli{VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO};
    uli.pushConstantRangeCount = 1;
    uli.pPushConstantRanges = &ur;
    VK_CHECK(vkCreatePipelineLayout(device, &uli, nullptr, &uiLayout));
}

void Pipelines::build(VkDevice device, VkRenderPass renderPass, VkFormat colorFormat) {
    if (colorFormat == builtFor) return;
    for (VkPipeline old : {voxel, water, ui}) vkDestroyPipeline(device, old, nullptr);  // nulo é permitido
    builtFor = colorFormat;
    VkShaderModule vv = createShader(device, kVoxelVert, sizeof(kVoxelVert));
    VkShaderModule vf = createShader(device, kVoxelFrag, sizeof(kVoxelFrag));
    VkShaderModule uv = createShader(device, kUiVert, sizeof(kUiVert));
    VkShaderModule uf = createShader(device, kUiFrag, sizeof(kUiFrag));

    auto stages = [](VkShaderModule v, VkShaderModule f, VkPipelineShaderStageCreateInfo* out) {
        out[0] = {VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO};
        out[0].stage = VK_SHADER_STAGE_VERTEX_BIT;
        out[0].module = v;
        out[0].pName = "main";
        out[1] = {VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO};
        out[1].stage = VK_SHADER_STAGE_FRAGMENT_BIT;
        out[1].module = f;
        out[1].pName = "main";
    };

    VkPipelineInputAssemblyStateCreateInfo ia{VK_STRUCTURE_TYPE_PIPELINE_INPUT_ASSEMBLY_STATE_CREATE_INFO};
    ia.topology = VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST;
    VkPipelineViewportStateCreateInfo vp{VK_STRUCTURE_TYPE_PIPELINE_VIEWPORT_STATE_CREATE_INFO};
    vp.viewportCount = 1;
    vp.scissorCount = 1;
    VkPipelineMultisampleStateCreateInfo ms{VK_STRUCTURE_TYPE_PIPELINE_MULTISAMPLE_STATE_CREATE_INFO};
    ms.rasterizationSamples = VK_SAMPLE_COUNT_1_BIT;
    VkDynamicState dyn[] = {VK_DYNAMIC_STATE_VIEWPORT, VK_DYNAMIC_STATE_SCISSOR};
    VkPipelineDynamicStateCreateInfo ds{VK_STRUCTURE_TYPE_PIPELINE_DYNAMIC_STATE_CREATE_INFO};
    ds.dynamicStateCount = 2;
    ds.pDynamicStates = dyn;

    // --- voxels
    {
        VkPipelineShaderStageCreateInfo st[2];
        stages(vv, vf, st);
        VkVertexInputBindingDescription bind{0, sizeof(ChunkVertex), VK_VERTEX_INPUT_RATE_VERTEX};
        VkVertexInputAttributeDescription attr[2] = {{0, 0, VK_FORMAT_R8G8B8A8_UINT, 0},
                                                     {1, 0, VK_FORMAT_R8G8B8A8_UINT, 4}};
        VkPipelineVertexInputStateCreateInfo vi{VK_STRUCTURE_TYPE_PIPELINE_VERTEX_INPUT_STATE_CREATE_INFO};
        vi.vertexBindingDescriptionCount = 1;
        vi.pVertexBindingDescriptions = &bind;
        vi.vertexAttributeDescriptionCount = 2;
        vi.pVertexAttributeDescriptions = attr;
        VkPipelineRasterizationStateCreateInfo rs{VK_STRUCTURE_TYPE_PIPELINE_RASTERIZATION_STATE_CREATE_INFO};
        rs.polygonMode = VK_POLYGON_MODE_FILL;
        rs.cullMode = VK_CULL_MODE_BACK_BIT;
        rs.frontFace = VK_FRONT_FACE_COUNTER_CLOCKWISE;
        rs.lineWidth = 1.0f;
        VkPipelineDepthStencilStateCreateInfo dss{VK_STRUCTURE_TYPE_PIPELINE_DEPTH_STENCIL_STATE_CREATE_INFO};
        dss.depthTestEnable = VK_TRUE;
        dss.depthWriteEnable = VK_TRUE;
        dss.depthCompareOp = VK_COMPARE_OP_LESS;
        VkPipelineColorBlendAttachmentState cba{};
        cba.colorWriteMask = 0xF;
        VkPipelineColorBlendStateCreateInfo cb{VK_STRUCTURE_TYPE_PIPELINE_COLOR_BLEND_STATE_CREATE_INFO};
        cb.attachmentCount = 1;
        cb.pAttachments = &cba;
        VkGraphicsPipelineCreateInfo pi{VK_STRUCTURE_TYPE_GRAPHICS_PIPELINE_CREATE_INFO};
        pi.stageCount = 2;
        pi.pStages = st;
        pi.pVertexInputState = &vi;
        pi.pInputAssemblyState = &ia;
        pi.pViewportState = &vp;
        pi.pRasterizationState = &rs;
        pi.pMultisampleState = &ms;
        pi.pDepthStencilState = &dss;
        pi.pColorBlendState = &cb;
        pi.pDynamicState = &ds;
        pi.layout = voxelLayout;
        pi.renderPass = renderPass;
        VK_CHECK(vkCreateGraphicsPipelines(device, VK_NULL_HANDLE, 1, &pi, nullptr, &voxel));

        // Água: mesmo vértice/shader, com blend, sem escrever profundidade (não esconde o
        // que está atrás dela) e sem culling (a superfície é vista também de baixo).
        rs.cullMode = VK_CULL_MODE_NONE;
        dss.depthWriteEnable = VK_FALSE;
        dss.depthCompareOp = VK_COMPARE_OP_LESS_OR_EQUAL;
        cba.blendEnable = VK_TRUE;
        cba.srcColorBlendFactor = VK_BLEND_FACTOR_SRC_ALPHA;
        cba.dstColorBlendFactor = VK_BLEND_FACTOR_ONE_MINUS_SRC_ALPHA;
        cba.colorBlendOp = VK_BLEND_OP_ADD;
        cba.srcAlphaBlendFactor = VK_BLEND_FACTOR_ONE;
        cba.dstAlphaBlendFactor = VK_BLEND_FACTOR_ONE_MINUS_SRC_ALPHA;
        cba.alphaBlendOp = VK_BLEND_OP_ADD;
        VK_CHECK(vkCreateGraphicsPipelines(device, VK_NULL_HANDLE, 1, &pi, nullptr, &water));
    }
    // --- UI (2D, alpha blending, sem profundidade)
    {
        VkPipelineShaderStageCreateInfo st[2];
        stages(uv, uf, st);
        VkVertexInputBindingDescription bind{0, sizeof(UiVertex), VK_VERTEX_INPUT_RATE_VERTEX};
        VkVertexInputAttributeDescription attr[2] = {{0, 0, VK_FORMAT_R32G32_SFLOAT, 0},
                                                     {1, 0, VK_FORMAT_R8G8B8A8_UNORM, 8}};
        VkPipelineVertexInputStateCreateInfo vi{VK_STRUCTURE_TYPE_PIPELINE_VERTEX_INPUT_STATE_CREATE_INFO};
        vi.vertexBindingDescriptionCount = 1;
        vi.pVertexBindingDescriptions = &bind;
        vi.vertexAttributeDescriptionCount = 2;
        vi.pVertexAttributeDescriptions = attr;
        VkPipelineRasterizationStateCreateInfo rs{VK_STRUCTURE_TYPE_PIPELINE_RASTERIZATION_STATE_CREATE_INFO};
        rs.polygonMode = VK_POLYGON_MODE_FILL;
        rs.cullMode = VK_CULL_MODE_NONE;
        rs.lineWidth = 1.0f;
        VkPipelineDepthStencilStateCreateInfo dss{VK_STRUCTURE_TYPE_PIPELINE_DEPTH_STENCIL_STATE_CREATE_INFO};
        VkPipelineColorBlendAttachmentState cba{};
        cba.blendEnable = VK_TRUE;
        cba.srcColorBlendFactor = VK_BLEND_FACTOR_SRC_ALPHA;
        cba.dstColorBlendFactor = VK_BLEND_FACTOR_ONE_MINUS_SRC_ALPHA;
        cba.colorBlendOp = VK_BLEND_OP_ADD;
        cba.srcAlphaBlendFactor = VK_BLEND_FACTOR_ONE;
        cba.dstAlphaBlendFactor = VK_BLEND_FACTOR_ONE_MINUS_SRC_ALPHA;
        cba.alphaBlendOp = VK_BLEND_OP_ADD;
        cba.colorWriteMask = 0xF;
        VkPipelineColorBlendStateCreateInfo cb{VK_STRUCTURE_TYPE_PIPELINE_COLOR_BLEND_STATE_CREATE_INFO};
        cb.attachmentCount = 1;
        cb.pAttachments = &cba;
        VkGraphicsPipelineCreateInfo pi{VK_STRUCTURE_TYPE_GRAPHICS_PIPELINE_CREATE_INFO};
        pi.stageCount = 2;
        pi.pStages = st;
        pi.pVertexInputState = &vi;
        pi.pInputAssemblyState = &ia;
        pi.pViewportState = &vp;
        pi.pRasterizationState = &rs;
        pi.pMultisampleState = &ms;
        pi.pDepthStencilState = &dss;
        pi.pColorBlendState = &cb;
        pi.pDynamicState = &ds;
        pi.layout = uiLayout;
        pi.renderPass = renderPass;
        VK_CHECK(vkCreateGraphicsPipelines(device, VK_NULL_HANDLE, 1, &pi, nullptr, &ui));
    }
    vkDestroyShaderModule(device, vv, nullptr);
    vkDestroyShaderModule(device, vf, nullptr);
    vkDestroyShaderModule(device, uv, nullptr);
    vkDestroyShaderModule(device, uf, nullptr);
}

void Pipelines::destroy(VkDevice device) {
    for (VkPipeline p : {voxel, water, ui}) vkDestroyPipeline(device, p, nullptr);
    vkDestroyPipelineLayout(device, voxelLayout, nullptr);
    vkDestroyPipelineLayout(device, uiLayout, nullptr);
    *this = {};
}
