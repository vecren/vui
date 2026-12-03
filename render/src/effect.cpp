module;
#define SPV_ENABLE_UTILITY_CODE
#include <spirv_reflect.h>

module vui.render.effect;

using namespace rstd::prelude;
using namespace rstd::literals;

namespace vui {
namespace {
using Word = rstd::uint32_t;
constexpr Word max_params = 1024;

auto asset_name(const SpirvEffectAsset &asset) -> ref<str> {
    return asset.debug_name.is_empty() ? asset.entry_point : asset.debug_name;
}

auto reject(const SpirvEffectAsset &asset, ref<str> reason, EffectError error = EffectError::InvalidProgram)
    -> EffectError {
    rstd::io::eprintln("Vui SPIR-V effect '{}': {}", asset_name(asset), reason);
    return error;
}

struct Reflection {
    SpvReflectShaderModule module{};
    ~Reflection() { spvReflectDestroyShaderModule(&module); }
};

auto allowed_storage(Word storage) -> bool {
    return storage == SpvStorageClassInput || storage == SpvStorageClassOutput || storage == SpvStorageClassUniform ||
           storage == SpvStorageClassUniformConstant || storage == SpvStorageClassPrivate ||
           storage == SpvStorageClassFunction;
}

struct Declarations {
    struct MatrixStride {
        Word type;
        Word member;
    };
    Word inputs{};
    Word outputs{};
    Word descriptors{};
    Vec<MatrixStride> matrix_strides;

    auto has_matrix_stride(Word type, Word member) const -> bool {
        for (const auto &stride : matrix_strides)
            if (stride.type == type && stride.member == member)
                return true;
        return false;
    }
};

// Reflection describes the interface, not the fragment's instructions or memory model.
auto check_instructions(SpirvEffectAsset asset, Declarations &declarations) -> Option<EffectError> {
    const auto size = asset.words.len().to_primitive();
    const auto *words = asset.words.as_raw_ptr();
    if (size < 5 || words[0] != SpvMagicNumber || words[1] < 0x00010000u || words[1] > 0x00010300u ||
        (words[1] & 0xffu) != 0 || !words[3] || words[4])
        return Some(reject(asset, "expected native-word SPIR-V 1.0-1.3 for Vulkan 1.1"_str));

    bool memory_model = false;
    Word math_import{};
    for (rstd::size_t offset = 5; offset < size;) {
        const auto *inst = words + offset;
        const Word count = inst[0] >> 16;
        if (!count || count > size - offset)
            return Some(reject(asset, "truncated or empty instruction"_str));
        const auto op = static_cast<SpvOp>(inst[0] & 0xffffu);
        const auto unsupported = [&] {
            rstd::io::eprintln("Vui SPIR-V effect '{}': unsupported {} [{}] or operands at word {}", asset_name(asset),
                               SpvOpToString(op), Word(op), offset);
            return Some(EffectError::InvalidProgram);
        };
        if ((op >= SpvOpSpecConstantTrue && op <= SpvOpSpecConstantOp) ||
            (op >= SpvOpAtomicLoad && op <= SpvOpAtomicXor) ||
            (op >= SpvOpImageSampleDrefImplicitLod && op <= SpvOpImageWrite) || op == SpvOpAtomicFlagTestAndSet ||
            op == SpvOpAtomicFlagClear || op == SpvOpKill || op == SpvOpTerminateInvocation ||
            op == SpvOpDemoteToHelperInvocation || op == SpvOpCopyMemory || op == SpvOpCopyMemorySized ||
            op == SpvOpExtension || op == SpvOpTypeRuntimeArray || op == SpvOpTypeForwardPointer ||
            op == SpvOpExecutionModeId || op == SpvOpDecorationGroup || op == SpvOpGroupDecorate ||
            op == SpvOpGroupMemberDecorate || op == SpvOpDecorateId || op == SpvOpControlBarrier ||
            op == SpvOpMemoryBarrier)
            return unsupported();

        switch (op) {
        case SpvOpMemoryModel:
            if (memory_model || count != 3 || inst[1] != SpvAddressingModelLogical || inst[2] != SpvMemoryModelGLSL450)
                return unsupported();
            memory_model = true;
            break;
        case SpvOpExecutionMode:
            if (count != 3 || inst[2] != SpvExecutionModeOriginUpperLeft)
                return unsupported();
            break;
        case SpvOpExtInstImport: {
            constexpr char name[] = "GLSL.std.450";
            if (count != 2 + (sizeof(name) + 3) / 4 || math_import)
                return unsupported();
            for (Word i = 0; i < (count - 2) * 4; ++i) {
                const auto expected = i < sizeof(name) ? Word(name[i]) : 0;
                if (((inst[2 + i / 4] >> (8 * (i % 4))) & 0xffu) != expected)
                    return unsupported();
            }
            math_import = inst[1];
            break;
        }
        case SpvOpExtInst:
            if (count < 5 || !math_import || inst[3] != math_import)
                return unsupported();
            break;
        case SpvOpDecorate:
            if (count < 3 || inst[2] == SpvDecorationIndex || inst[2] == SpvDecorationComponent ||
                inst[2] == SpvDecorationCentroid || inst[2] == SpvDecorationSample)
                return unsupported();
            break;
        case SpvOpMemberDecorate:
            if (count < 4)
                return unsupported();
            if (inst[3] == SpvDecorationMatrixStride) {
                // Reflect omits the matrix stride when the decorated member is an array of matrices.
                if (count != 5 || inst[4] != 16 || declarations.has_matrix_stride(inst[1], inst[2]))
                    return unsupported();
                declarations.matrix_strides.push(Declarations::MatrixStride{inst[1], inst[2]});
            }
            break;
        case SpvOpTypePointer:
            if (count != 4 || !allowed_storage(inst[2]))
                return unsupported();
            break;
        case SpvOpVariable:
            if ((count != 4 && count != 5) || !allowed_storage(inst[3]))
                return unsupported();
            declarations.inputs += inst[3] == SpvStorageClassInput;
            declarations.outputs += inst[3] == SpvStorageClassOutput;
            declarations.descriptors += inst[3] == SpvStorageClassUniform || inst[3] == SpvStorageClassUniformConstant;
            break;
        case SpvOpImageSampleImplicitLod:
            if (count != 5)
                return unsupported();
            break;
        case SpvOpImageSampleExplicitLod:
            if (count != 7 || inst[5] != SpvImageOperandsLodMask)
                return unsupported();
            break;
        default:
            break;
        }
        offset += count;
    }
    if (!memory_model)
        return Some(reject(asset, "missing Logical GLSL450 memory model"_str));
    return None();
}

auto is_float_vec(const SpvReflectBlockVariable &var, Word components) -> bool {
    const auto *type = var.type_description;
    return type && type->op == SpvOpTypeVector && (type->type_flags & SPV_REFLECT_TYPE_FLAG_FLOAT) &&
           var.numeric.scalar.width == 32 && var.numeric.vector.component_count == components;
}

auto is_ubo(const SpvReflectDescriptorBinding &binding) -> bool {
    return binding.descriptor_type == SPV_REFLECT_DESCRIPTOR_TYPE_UNIFORM_BUFFER && binding.block.type_description &&
           (binding.block.type_description->decoration_flags & SPV_REFLECT_DECORATION_BLOCK);
}

auto is_engine_block(const SpvReflectBlockVariable &block, Word capacity) -> bool {
    if (block.padded_size != 16 + 64 * capacity || block.member_count != 2 || block.members[0].offset != 0 ||
        !block.members[0].word_offset.offset || !is_float_vec(block.members[0], 4))
        return false;
    const auto &slots = block.members[1];
    if (slots.offset != 16 || !slots.word_offset.offset || slots.array.dims_count != 1 ||
        slots.array.dims[0] != capacity || slots.array.stride != 64 || slots.member_count != 4 ||
        slots.padded_size != 64 * capacity)
        return false;
    for (Word i = 0; i < 4; ++i)
        if (slots.members[i].offset != i * 16 || !slots.members[i].word_offset.offset ||
            !is_float_vec(slots.members[i], 4))
            return false;
    return true;
}

struct Extent {
    Word alignment{};
    Word size{};
};

auto align_up(Word size, Word alignment) -> Word { return (size + alignment - 1) / alignment * alignment; }

auto std140(const SpvReflectBlockVariable &var, const Declarations &decl, bool matrix_stride = false) -> Extent {
    const auto *type = var.type_description;
    if (!type || var.array.dims_count > 1)
        return {};
    const auto flags = type->type_flags;
    Extent value{};
    if (flags & SPV_REFLECT_TYPE_FLAG_STRUCT) {
        const auto struct_id = type->struct_type_description ? type->struct_type_description->id : type->id;
        Word end{};
        for (Word i = 0; i < var.member_count; ++i) {
            const auto &member = var.members[i];
            const auto field = std140(member, decl, decl.has_matrix_stride(struct_id, i));
            if (!field.size || !member.word_offset.offset || member.offset > max_params || member.offset < end ||
                member.offset % field.alignment || field.size > max_params - member.offset)
                return {};
            end = member.offset + field.size;
        }
        value = {16, align_up(end, 16)};
    } else {
        if (!(flags & (SPV_REFLECT_TYPE_FLAG_INT | SPV_REFLECT_TYPE_FLAG_FLOAT)) || var.numeric.scalar.width != 32)
            return {};
        if (flags & SPV_REFLECT_TYPE_FLAG_MATRIX) {
            const auto matrix = var.numeric.matrix;
            const auto major =
                var.decoration_flags & (SPV_REFLECT_DECORATION_ROW_MAJOR | SPV_REFLECT_DECORATION_COLUMN_MAJOR);
            if (!matrix_stride || matrix.row_count < 2 || matrix.row_count > 4 || matrix.column_count < 2 ||
                matrix.column_count > 4 ||
                (major != SPV_REFLECT_DECORATION_ROW_MAJOR && major != SPV_REFLECT_DECORATION_COLUMN_MAJOR))
                return {};
            value = {16, 16 * (major == SPV_REFLECT_DECORATION_ROW_MAJOR ? matrix.row_count : matrix.column_count)};
        } else if (flags & SPV_REFLECT_TYPE_FLAG_VECTOR) {
            const auto n = var.numeric.vector.component_count;
            if (n < 2 || n > 4)
                return {};
            value = {n == 2 ? 8u : 16u, n * 4};
        } else {
            value = {4, 4};
        }
    }
    if (var.array.dims_count) {
        const auto stride = align_up(value.size, 16);
        const auto length = var.array.dims[0];
        if (!stride || var.array.stride != stride || !length || length > max_params / stride)
            return {};
        value = {16, length * stride};
    }
    return value;
}

auto is_sampler(const SpvReflectDescriptorBinding &binding) -> bool {
    const auto *type = binding.type_description;
    return binding.descriptor_type == SPV_REFLECT_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER && type &&
           (type->type_flags & SPV_REFLECT_TYPE_FLAG_FLOAT) && type->traits.numeric.scalar.width == 32 &&
           binding.image.dim == SpvDim2D && !binding.image.depth && !binding.image.arrayed && !binding.image.ms &&
           binding.image.sampled == 1 && binding.image.image_format == SpvImageFormatUnknown;
}

auto io_matches(const SpvReflectInterfaceVariable &var, SpvReflectFormat format) -> bool {
    constexpr auto forbidden =
        SPV_REFLECT_DECORATION_BUILT_IN | SPV_REFLECT_DECORATION_FLAT | SPV_REFLECT_DECORATION_NOPERSPECTIVE;
    return var.location == 0 && var.format == format && !var.member_count && !var.array.dims_count &&
           !(var.decoration_flags & forbidden);
}

auto check_interface(SpirvEffectAsset asset, const SpvReflectShaderModule &module, const Declarations &decl)
    -> Option<EffectError> {
    if (module.entry_point_count != 1 || module.spirv_execution_model != SpvExecutionModelFragment ||
        !module.entry_point_name || asset.entry_point.is_empty() ||
        rstd::ffi::CStr::from_ptr(module.entry_point_name).to_str().unwrap_or(""_str) != asset.entry_point)
        return Some(reject(asset, "expected one Fragment entry with the requested name"_str));
    const auto &entry = module.entry_points[0];
    if (entry.execution_mode_count != 1 || entry.execution_modes[0] != SpvExecutionModeOriginUpperLeft)
        return Some(reject(asset, "only OriginUpperLeft fragment execution mode is supported"_str));

    bool shader = false;
    for (Word i = 0; i < module.capability_count; ++i) {
        const auto cap = module.capabilities[i].value;
        if (cap == SpvCapabilityShader)
            shader = true;
        else if (cap != SpvCapabilityMatrix)
            return Some(reject(asset, "unsupported SPIR-V capability"_str));
    }
    if (!shader)
        return Some(reject(asset, "missing Shader capability"_str));
    if (decl.inputs != 1 || decl.outputs != 1 || entry.input_variable_count != 1 || entry.output_variable_count != 1 ||
        !io_matches(*entry.input_variables[0], SPV_REFLECT_FORMAT_R32G32_SFLOAT) ||
        !io_matches(*entry.output_variables[0], SPV_REFLECT_FORMAT_R32G32B32A32_SFLOAT))
        return Some(reject(asset, "expected only location 0 vec2 input and location 0 vec4 output"_str));
    if (module.push_constant_block_count || module.spec_constant_count)
        return Some(reject(asset, "push and specialization constants are not supported"_str));

    const Word count = 1 + bool(asset.layout.params_bytes) + asset.layout.sampler_count;
    if (decl.descriptors != count || module.descriptor_binding_count != count)
        return Some(
            reject(asset, "descriptor count does not match the requested layout"_str, EffectError::InvalidBindings));
    bool seen[2 + max_effect_inputs]{};
    for (Word i = 0; i < module.descriptor_binding_count; ++i) {
        const auto &binding = module.descriptor_bindings[i];
        const auto b = binding.binding;
        if (binding.set != 0 || b >= 2 + asset.layout.sampler_count || seen[b] ||
            (b == 1 && !asset.layout.params_bytes) || binding.count != 1 || binding.array.dims_count) {
            rstd::io::eprintln(
                "Vui SPIR-V effect '{}': unexpected, duplicate or array descriptor at set {}, binding {}",
                asset_name(asset), binding.set, b);
            return Some(EffectError::InvalidBindings);
        }
        seen[b] = true;
        if (b == 0 && (!is_ubo(binding) || !is_engine_block(binding.block, asset.layout.input_capacity())))
            return Some(reject(asset, "binding 0 does not match the requested Vui effect ABI"_str,
                               EffectError::InvalidBindings));
        if (b == 1) {
            const auto reflected = is_ubo(binding) ? std140(binding.block, decl).size : 0;
            if (!reflected)
                return Some(reject(asset,
                                   "binding 1 requires a std140 UBO with scalar, vector, matrix, struct or "
                                   "one-dimensional array members"_str,
                                   EffectError::InvalidBindings));
            if (reflected != asset.layout.params_bytes || binding.block.padded_size != reflected) {
                rstd::io::eprintln("Vui SPIR-V effect '{}': binding 1 has {} bytes (std140), expected {}",
                                   asset_name(asset), reflected, asset.layout.params_bytes);
                return Some(EffectError::InvalidBindings);
            }
        }
        if (b >= 2 && !is_sampler(binding))
            return Some(reject(asset, "bindings 2-5 must be consecutive combined sampler2D descriptors"_str,
                               EffectError::InvalidBindings));
    }
    return None();
}
} // namespace

auto load_spirv_effect(SpirvEffectAsset asset) -> Result<EffectProgram, EffectError> {
    if (!asset.layout.valid() || asset.layout.params_bytes % 16)
        return Err(reject(asset, "invalid ABI version, sampler count or std140 parameter byte count"_str,
                          EffectError::InvalidBindings));
    Declarations declarations;
    if (auto error = check_instructions(asset, declarations); error)
        return Err(*error);

    Reflection reflected;
    const auto result =
        spvReflectCreateShaderModule2(SPV_REFLECT_MODULE_FLAG_NO_COPY, asset.words.len().to_primitive() * sizeof(Word),
                                      asset.words.as_raw_ptr(), &reflected.module);
    if (result != SPV_REFLECT_RESULT_SUCCESS) {
        rstd::io::eprintln("Vui SPIR-V effect '{}': SPIRV-Reflect rejected the binary (error {})", asset_name(asset),
                           int(result));
        return Err(EffectError::InvalidProgram);
    }
    if (auto error = check_interface(asset, reflected.module, declarations); error)
        return Err(*error);
    return Ok(detail::EffectProgramAccess::from_validated(asset.layout, Vec<Word>::from(asset.words),
                                                          String::make(asset.entry_point)));
}
} // namespace vui
