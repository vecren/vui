module vui.render.effect;
import :spirv;
import spirvto;

using namespace rstd::prelude;
using namespace rstd::literals;

namespace vui {
namespace {
namespace spv = spirvto::spv;
using spv::Op;
using spirvto::Word;
constexpr Word max_params = 1024;

auto asset_name(const SpirvEffectAsset &asset) -> ref<str> {
    return asset.debug_name.is_empty() ? asset.entry_point : asset.debug_name;
}

auto reject(const SpirvEffectAsset &asset, ref<str> reason, EffectError error = EffectError::InvalidProgram)
    -> EffectError {
    rstd::io::eprintln("Vui SPIR-V effect '{}': {}", asset_name(asset), reason);
    return error;
}

auto allowed_storage(spv::StorageClass storage) -> bool {
    return storage == spv::StorageClass::Input || storage == spv::StorageClass::Output ||
           storage == spv::StorageClass::Uniform || storage == spv::StorageClass::UniformConstant ||
           storage == spv::StorageClass::Private || storage == spv::StorageClass::Function;
}

struct Declarations {
    Word inputs {};
    Word outputs {};
    Word descriptors {};
};

auto check_instructions(SpirvEffectAsset asset, const spirvto::Module &module, Declarations &declarations)
    -> Option<EffectError> {
    if (module.version() > 0x00010300u)
        return Some(reject(asset, "expected native-word SPIR-V 1.0-1.3 for Vulkan 1.1"_str));

    bool memory_model = false;
    bool shader = false;
    Word math_import {};
    for (const auto &inst : module.instructions()) {
        const auto op = inst.op;
        const auto unsupported = [&] {
            rstd::io::eprintln("Vui SPIR-V effect '{}': unsupported opcode {} or operands at word {}", asset_name(asset), Word(op), inst.offset);
            return Some(EffectError::InvalidProgram);
        };
        if ((op >= Op::SpecConstantTrue && op <= Op::SpecConstantOp) ||
            (op >= Op::AtomicLoad && op <= Op::AtomicXor) ||
            (op >= Op::ImageSampleDrefImplicitLod && op <= Op::ImageWrite) || op == Op::AtomicFlagTestAndSet ||
            op == Op::AtomicFlagClear || op == Op::Kill || op == Op::TerminateInvocation ||
            op == Op::DemoteToHelperInvocation || op == Op::CopyMemory || op == Op::CopyMemorySized ||
            op == Op::Extension || op == Op::TypeRuntimeArray || op == Op::TypeForwardPointer ||
            op == Op::ExecutionModeId || op == Op::DecorationGroup || op == Op::GroupDecorate ||
            op == Op::GroupMemberDecorate || op == Op::DecorateId || op == Op::ControlBarrier ||
            op == Op::MemoryBarrier)
            return unsupported();

        switch (op) {
        case Op::Capability: {
            const auto capability = static_cast<spv::Capability>(inst.value(1));
            if (capability == spv::Capability::Shader)
                shader = true;
            else if (capability != spv::Capability::Matrix)
                return Some(reject(asset, "unsupported SPIR-V capability"_str));
            break;
        }
        case Op::MemoryModel:
            if (memory_model || inst.value(1) != Word(spv::AddressingModel::Logical) ||
                inst.value(2) != Word(spv::MemoryModel::GLSL450))
                return unsupported();
            memory_model = true;
            break;
        case Op::ExecutionMode:
            if (inst.count != 3 || inst.value(2) != Word(spv::ExecutionMode::OriginUpperLeft))
                return unsupported();
            break;
        case Op::ExtInstImport:
            if (math_import || module.extended_instruction_set(inst.result) != spirvto::ExtendedInstructionSet::Glsl450)
                return unsupported();
            math_import = inst.result;
            break;
        case Op::ExtInst:
            if (!math_import || inst.value(3) != math_import)
                return unsupported();
            break;
        case Op::Decorate: {
            const auto decoration = static_cast<spv::Decoration>(inst.value(2));
            if (decoration == spv::Decoration::Index || decoration == spv::Decoration::Component ||
                decoration == spv::Decoration::Centroid || decoration == spv::Decoration::Sample)
                return unsupported();
            break;
        }
        case Op::MemberDecorate:
            if (inst.value(3) == Word(spv::Decoration::MatrixStride) && inst.value(4) != 16)
                return unsupported();
            break;
        case Op::TypePointer:
            if (!allowed_storage(static_cast<spv::StorageClass>(inst.value(2))))
                return unsupported();
            break;
        case Op::Variable: {
            const auto storage = static_cast<spv::StorageClass>(inst.value(3));
            if (!allowed_storage(storage))
                return unsupported();
            declarations.inputs += storage == spv::StorageClass::Input;
            declarations.outputs += storage == spv::StorageClass::Output;
            declarations.descriptors += storage == spv::StorageClass::Uniform ||
                                        storage == spv::StorageClass::UniformConstant;
            break;
        }
        case Op::ImageSampleImplicitLod:
            if (inst.count != 5)
                return unsupported();
            break;
        case Op::ImageSampleExplicitLod:
            if (inst.count != 7 || inst.value(5) != Word(spv::ImageOperands::Lod))
                return unsupported();
            break;
        default:
            break;
        }
    }
    if (!memory_model)
        return Some(reject(asset, "missing Logical GLSL450 memory model"_str));
    if (!shader)
        return Some(reject(asset, "missing Shader capability"_str));
    return None();
}

auto is_float_vector(const spirvto::NumericType &type, Word components) -> bool {
    return type.scalar_kind == spirvto::ScalarKind::Float && type.scalar_width == 32 &&
           type.vector_components == components && !type.matrix_columns;
}

auto is_engine_block(const spirvto::BlockVariable &block, Word capacity) -> bool {
    if (block.size != 16 + 64 * capacity || block.members.len() != usize(2))
        return false;
    const auto &constants = block.members[usize(0)];
    if (constants.offset != 0 || !constants.array_dimensions.is_empty() ||
        !is_float_vector(constants.numeric, 4))
        return false;
    const auto &slots = block.members[usize(1)];
    if (slots.offset != 16 || slots.array_dimensions.len() != usize(1) ||
        slots.array_dimensions[usize(0)] != capacity || slots.array_stride != 64 ||
        slots.members.len() != usize(4) || slots.size != 64 * capacity)
        return false;
    for (usize i {}; i < slots.members.len(); ++i) {
        const auto &field = slots.members[i];
        if (field.offset != i.to_primitive() * 16 || !field.array_dimensions.is_empty() ||
            !is_float_vector(field.numeric, 4))
            return false;
    }
    return true;
}

struct Extent {
    Word alignment {};
    Word size {};
};

auto align_up(Word size, Word alignment) -> Word { return (size + alignment - 1) / alignment * alignment; }

auto std140(const spirvto::BlockVariable &var) -> Extent {
    if (var.array_dimensions.len() > usize(1))
        return {};
    Extent value {};
    if (!var.members.is_empty()) {
        Word end {};
        for (const auto &member : var.members) {
            const auto field = std140(member);
            if (!field.size || member.offset > max_params || member.offset < end ||
                member.offset % field.alignment || field.size > max_params - member.offset)
                return {};
            end = member.offset + field.size;
        }
        value = { 16, align_up(end, 16) };
    } else {
        const auto &type = var.numeric;
        if (type.scalar_width != 32 ||
            (type.scalar_kind != spirvto::ScalarKind::SignedInteger &&
             type.scalar_kind != spirvto::ScalarKind::UnsignedInteger &&
             type.scalar_kind != spirvto::ScalarKind::Float))
            return {};
        if (type.matrix_columns) {
            if (var.matrix_stride != 16 || type.matrix_rows < 2 || type.matrix_rows > 4 ||
                type.matrix_columns < 2 || type.matrix_columns > 4 || var.matrix_major == spirvto::MatrixMajor::None)
                return {};
            value = { 16, 16 * (var.matrix_major == spirvto::MatrixMajor::Row ? type.matrix_rows : type.matrix_columns) };
        } else if (type.vector_components > 1) {
            const auto n = type.vector_components;
            if (n > 4)
                return {};
            value = { n == 2 ? 8u : 16u, n * 4 };
        } else {
            value = { 4, 4 };
        }
    }
    if (!var.array_dimensions.is_empty()) {
        const auto stride = align_up(value.size, 16);
        const auto length = var.array_dimensions[usize(0)];
        if (!stride || var.array_stride != stride || !length || length > max_params / stride)
            return {};
        value = { 16, length * stride };
    }
    return value;
}

auto is_sampler(const spirvto::DescriptorBinding &binding) -> bool {
    if (binding.type != spirvto::DescriptorType::CombinedImageSampler || !binding.image)
        return false;
    const auto &image = *binding.image;
    return image.dimension == spv::Dim::_2D && !image.depth && !image.arrayed && !image.multisampled &&
           image.sampled == 1 && image.format == spv::ImageFormat::Unknown &&
           is_float_vector(image.sampled_type, 1);
}

auto io_matches(const spirvto::InterfaceVariable &var, Word components) -> bool {
    return var.location == 0 && !var.component && !var.built_in && !var.flat && !var.no_perspective &&
           var.members.is_empty() && var.array_dimensions.is_empty() && is_float_vector(var.numeric, components);
}

auto check_interface(SpirvEffectAsset asset, const spirvto::Reflection &reflection, const Declarations &decl)
    -> Option<EffectError> {
    if (reflection.entry_point_count != 1 || reflection.execution_model != spv::ExecutionModel::Fragment ||
        asset.entry_point.is_empty() || reflection.entry_point.as_str() != asset.entry_point)
        return Some(reject(asset, "expected one Fragment entry with the requested name"_str));
    if (reflection.execution_modes.len() != usize(1) ||
        reflection.execution_modes[usize(0)] != spv::ExecutionMode::OriginUpperLeft)
        return Some(reject(asset, "only OriginUpperLeft fragment execution mode is supported"_str));
    if (decl.inputs != 1 || decl.outputs != 1 || reflection.inputs.len() != usize(1) ||
        reflection.outputs.len() != usize(1) || !io_matches(reflection.inputs[usize(0)], 2) ||
        !io_matches(reflection.outputs[usize(0)], 4))
        return Some(reject(asset, "expected only location 0 vec2 input and location 0 vec4 output"_str));

    const Word count = 1 + bool(asset.layout.params_bytes) + asset.layout.sampler_count;
    if (decl.descriptors != count || reflection.bindings.len() != usize(count))
        return Some(
            reject(asset, "descriptor count does not match the requested layout"_str, EffectError::InvalidBindings));
    bool seen[2 + max_effect_inputs] {};
    for (const auto &binding : reflection.bindings) {
        const auto b = binding.binding;
        if (binding.set != 0 || b >= 2 + asset.layout.sampler_count || seen[b] ||
            (b == 1 && !asset.layout.params_bytes) || binding.count != 1 || !binding.array_dimensions.is_empty()) {
            rstd::io::eprintln(
                "Vui SPIR-V effect '{}': unexpected, duplicate or array descriptor at set {}, binding {}",
                asset_name(asset),
                binding.set,
                b);
            return Some(EffectError::InvalidBindings);
        }
        seen[b] = true;
        const bool ubo = binding.type == spirvto::DescriptorType::UniformBuffer;
        if (b == 0 && (!ubo || !is_engine_block(binding.block, asset.layout.input_capacity())))
            return Some(reject(asset, "binding 0 does not match the requested Vui effect ABI"_str, EffectError::InvalidBindings));
        if (b == 1) {
            const auto reflected = ubo ? std140(binding.block).size : 0;
            if (!reflected)
                return Some(reject(asset,
                                   "binding 1 requires a std140 UBO with scalar, vector, matrix, struct or "
                                   "one-dimensional array members"_str,
                                   EffectError::InvalidBindings));
            if (reflected != asset.layout.params_bytes) {
                rstd::io::eprintln("Vui SPIR-V effect '{}': binding 1 has {} bytes (std140), expected {}",
                                   asset_name(asset),
                                   reflected,
                                   asset.layout.params_bytes);
                return Some(EffectError::InvalidBindings);
            }
        }
        if (b >= 2 && !is_sampler(binding))
            return Some(reject(asset, "expected consecutive combined sampler2D descriptors starting at binding 2"_str, EffectError::InvalidBindings));
    }
    return None();
}

auto report_spirv_error(SpirvEffectAsset asset, spirvto::Error error, EffectError category) -> EffectError {
    rstd::io::eprintln("Vui SPIR-V effect '{}': spirvto error {} at word {}", asset_name(asset), Word(error.kind), error.word_offset);
    return category;
}
} // namespace

auto load_spirv_effect(SpirvEffectAsset asset) -> Result<EffectProgram, EffectError> {
    if (!asset.layout.valid() || asset.layout.params_bytes % 16)
        return Err(reject(asset, "invalid ABI version, sampler count or std140 parameter byte count"_str, EffectError::InvalidBindings));
    auto module = spirvto::Module::parse(asset.words);
    if (module.is_err())
        return Err(report_spirv_error(asset, module.unwrap_err(), EffectError::InvalidProgram));
    Declarations declarations;
    if (auto error = check_instructions(asset, *module, declarations); error)
        return Err(*error);

    auto reflection = spirvto::reflect(*module, asset.entry_point);
    if (reflection.is_err()) {
        const auto error = reflection.unwrap_err();
        const auto category = error.kind == spirvto::ErrorKind::MissingDecoration ? EffectError::InvalidBindings
                                                                                  : EffectError::InvalidProgram;
        return Err(report_spirv_error(asset, error, category));
    }
    if (auto error = check_interface(asset, *reflection, declarations); error)
        return Err(*error);
    return Ok(detail::EffectProgramAccess::from_validated(asset.layout, asset.words, asset.entry_point));
}
} // namespace vui
