#include <gtest/gtest.h>

#include <Engine/Aether/Core/OperationRegistry.h>
#include <Engine/Aether/Modules/Module.h>

using namespace Elixir::Aether::Core;
using namespace Elixir::Aether::Modules;

namespace
{
    class OperationDefinitionTest : public testing::TestWithParam<const Operation*> {};

    SGPUOperand MakeOperand(ModuleCompileContext& context, EOperandInput type)
    {
        switch (type)
        {
            case EOperandInput::Target:
            case EOperandInput::Float: return context.Scalar(2.0f);
            case EOperandInput::Float3: return context.Vector(glm::vec3(2.0f));
            case EOperandInput::Float4: return context.Value(glm::vec4(2.0f));
            case EOperandInput::UInt: return context.UInt(UINT32_MAX);
            case EOperandInput::Curve: return context.Curve("missing");
        }
        ADD_FAILURE() << "Unknown operand type.";
        return { static_cast<EOperandInput>(UINT8_MAX), 0 };
    }
}

TEST_P(OperationDefinitionTest, ValidatesEveryInputAndKeepsEmissionAtomic)
{
    SCompiledModuleData operations;
    const std::vector<SCompiledParameter> parameters;
    ModuleCompileContext context(operations, parameters, "Emitter", 1.0f);
    const auto* operation = FindOperation(GetParam()->GetDefinition().Type);
    ASSERT_NE(operation, nullptr);
    EXPECT_EQ(operation, GetParam());
    const auto* definition = &operation->GetDefinition();
    const auto type = GetParam()->GetDefinition().Type;
    const auto target = type == EOperationType::SetGroupIdFromSpawnOrder
        ? EParticleAttribute::GroupId : EParticleAttribute::Temp0;
    std::vector<SGPUOperand> operands;
    for (const auto type : definition->Inputs) operands.push_back(MakeOperand(context, type));

    // Emit uses an initializer list; path samples include eight distance-table blocks.
    const auto emit = [&] {
        switch (operands.size())
        {
            case 1: context.Emit(GetParam()->GetDefinition().Type, target, {operands[0]}); break;
            case 2: context.Emit(GetParam()->GetDefinition().Type, target, {operands[0], operands[1]}); break;
            case 3: context.Emit(GetParam()->GetDefinition().Type, target, {operands[0], operands[1], operands[2]}); break;
            case 4: context.Emit(GetParam()->GetDefinition().Type, target, {operands[0], operands[1], operands[2], operands[3]}); break;
            case 5: context.Emit(GetParam()->GetDefinition().Type, target, {operands[0], operands[1], operands[2], operands[3], operands[4]}); break;
            case 6: context.Emit(GetParam()->GetDefinition().Type, target, {operands[0], operands[1], operands[2], operands[3], operands[4], operands[5]}); break;
            case 7: context.Emit(GetParam()->GetDefinition().Type, target, {operands[0], operands[1], operands[2], operands[3], operands[4], operands[5], operands[6]}); break;
            case 8: context.Emit(GetParam()->GetDefinition().Type, target, {operands[0], operands[1], operands[2], operands[3], operands[4], operands[5], operands[6], operands[7]}); break;
            case 9: context.Emit(GetParam()->GetDefinition().Type, target, {operands[0], operands[1], operands[2], operands[3], operands[4], operands[5], operands[6], operands[7], operands[8]}); break;
            case 15:
                context.Emit(
                    GetParam()->GetDefinition().Type,
                    target,
                    {
                        operands[0],
                        operands[1],
                        operands[2],
                        operands[3],
                        operands[4],
                        operands[5],
                        operands[6],
                        operands[7],
                        operands[8],
                        operands[9],
                        operands[10],
                        operands[11],
                        operands[12],
                        operands[13],
                        operands[14]
                    }
                );
                break;
            default: FAIL() << "Unexpected current operation arity";
        }
    };
    emit();
    ASSERT_EQ(operations.Operations.size(), 1u);
    EXPECT_EQ(operations.Operations[0].Type, GetParam()->GetDefinition().Type);
    EXPECT_EQ(operations.Operations[0].OperandCount, operands.size());
    context.Emit(GetParam()->GetDefinition().Type, target, {});
    for (size_t index = 0; index < operands.size(); ++index)
    {
        const auto original = operands[index];
        operands[index] = definition->Inputs[index] == EOperandInput::UInt
            ? context.Scalar(1.0f) : context.UInt(1u);
        emit();
        EXPECT_EQ(operations.Operations.size(), 1u) << "argument " << index;
        EXPECT_EQ(operations.Operands.size(), operands.size()) << "argument " << index;
        operands[index] = original;
    }
    EXPECT_EQ(operations.Operations.size(), 1u);
    EXPECT_EQ(operations.Operands.size(), operands.size());
}

INSTANTIATE_TEST_SUITE_P(AllOperations, OperationDefinitionTest,
    testing::ValuesIn(GetOperations()));

TEST_P(OperationDefinitionTest, DefinesValidDestinationsForItsRuntimeImplementation)
{
    const auto* operation = GetParam();
    const auto type = operation->GetDefinition().Type;
    for (uint32_t value = 0; value <= uint32_t(EParticleAttribute::Temp3); ++value)
    {
        const auto target = EParticleAttribute(value);
        bool expected = target != EParticleAttribute::GroupId;
        if (type == EOperationType::SetLiteral || type == EOperationType::CopyFromAttribute)
            expected = true;
        else if (type == EOperationType::SetGroupIdFromSpawnOrder)
            expected = target == EParticleAttribute::GroupId;
        else if (type == EOperationType::SampleCurlNoise || type == EOperationType::SamplePath)
            expected = target == EParticleAttribute::Position ||
                target == EParticleAttribute::Velocity ||
                target == EParticleAttribute::Tangent ||
                (target >= EParticleAttribute::Temp0 && target <= EParticleAttribute::Temp3);

        EXPECT_EQ(operation->IsValidTarget(target), expected) << "target " << value;
    }
    EXPECT_FALSE(operation->IsValidTarget(EParticleAttribute(UINT32_MAX)));
}

TEST(OperationCatalogTest, RejectsUnknownOperationWithoutWritingTables)
{
    SCompiledModuleData operations;
    const std::vector<SCompiledParameter> parameters;
    ModuleCompileContext context(operations, parameters, "Emitter", 1.0f);
    const auto unknown = static_cast<EOperationType>(UINT32_MAX);
    EXPECT_EQ(FindOperation(unknown), nullptr);
    context.Emit(unknown, EParticleAttribute::Temp0, {});
    EXPECT_TRUE(operations.Operations.empty());
    EXPECT_TRUE(operations.Operands.empty());
}
