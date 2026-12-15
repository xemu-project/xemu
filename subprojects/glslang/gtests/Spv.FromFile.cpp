 //
// Copyright (C) 2016 Google, Inc.
// Copyright (C) 2019, 2022-2024 Arm Limited.
// Modifications Copyright (C) 2020 Advanced Micro Devices, Inc. All rights reserved.
//
// All rights reserved.
//
// Redistribution and use in source and binary forms, with or without
// modification, are permitted provided that the following conditions
// are met:
//
//    Redistributions of source code must retain the above copyright
//    notice, this list of conditions and the following disclaimer.
//
//    Redistributions in binary form must reproduce the above
//    copyright notice, this list of conditions and the following
//    disclaimer in the documentation and/or other materials provided
//    with the distribution.
//
//    Neither the name of Google Inc. nor the names of its
//    contributors may be used to endorse or promote products derived
//    from this software without specific prior written permission.
//
// THIS SOFTWARE IS PROVIDED BY THE COPYRIGHT HOLDERS AND CONTRIBUTORS
// "AS IS" AND ANY EXPRESS OR IMPLIED WARRANTIES, INCLUDING, BUT NOT
// LIMITED TO, THE IMPLIED WARRANTIES OF MERCHANTABILITY AND FITNESS
// FOR A PARTICULAR PURPOSE ARE DISCLAIMED. IN NO EVENT SHALL THE
// COPYRIGHT HOLDERS OR CONTRIBUTORS BE LIABLE FOR ANY DIRECT, INDIRECT,
// INCIDENTAL, SPECIAL, EXEMPLARY, OR CONSEQUENTIAL DAMAGES (INCLUDING,
// BUT NOT LIMITED TO, PROCUREMENT OF SUBSTITUTE GOODS OR SERVICES;
// LOSS OF USE, DATA, OR PROFITS; OR BUSINESS INTERRUPTION) HOWEVER
// CAUSED AND ON ANY THEORY OF LIABILITY, WHETHER IN CONTRACT, STRICT
// LIABILITY, OR TORT (INCLUDING NEGLIGENCE OR OTHERWISE) ARISING IN
// ANY WAY OUT OF THE USE OF THIS SOFTWARE, EVEN IF ADVISED OF THE
// POSSIBILITY OF SUCH DAMAGE.

#include <algorithm>

#include <gtest/gtest.h>

#include "TestFixture.h"

namespace glslangtest {
namespace {

struct IoMapData {
    const char* fileName;
    const char* entryPoint;
    int baseSamplerBinding;
    int baseTextureBinding;
    int baseImageBinding;
    int baseUboBinding;
    int baseSsboBinding;
    bool autoMapBindings;
    bool flattenUniforms;
    bool relaxSetBindingLimits;
};

std::string FileNameAsCustomTestSuffixIoMap(
    const ::testing::TestParamInfo<IoMapData>& info) {
    std::string name = info.param.fileName;
    // A valid test case suffix cannot have '.' and '-' inside.
    std::replace(name.begin(), name.end(), '.', '_');
    std::replace(name.begin(), name.end(), '-', '_');
    return name;
}

using CompileVulkanToSpirvTest = GlslangTest<::testing::TestWithParam<std::string>>;
using CompileVulkanToSpirvRelaxSetBindingLimitsTest = GlslangTest<::testing::TestWithParam<std::string>>;
using CompileVulkanToSpirvTestNoLink = GlslangTest<::testing::TestWithParam<std::string>>;
using CompileToSpirv14TestNoLink = GlslangTest<::testing::TestWithParam<std::string>>;
using CompileVulkanToSpirvDeadCodeElimTest = GlslangTest<::testing::TestWithParam<std::string>>;
using CompileVulkan1_1ToSpirvTest = GlslangTest<::testing::TestWithParam<std::string>>;
using CompileToSpirv14Test = GlslangTest<::testing::TestWithParam<std::string>>;
using CompileToSpirv16Test = GlslangTest<::testing::TestWithParam<std::string>>;
using CompileOpenGLToSpirvTest = GlslangTest<::testing::TestWithParam<std::string>>;
using VulkanSemantics = GlslangTest<::testing::TestWithParam<std::string>>;
using OpenGLSemantics = GlslangTest<::testing::TestWithParam<std::string>>;
using VulkanAstSemantics = GlslangTest<::testing::TestWithParam<std::string>>;
using HlslIoMap = GlslangTest<::testing::TestWithParam<IoMapData>>;
using GlslIoMap = GlslangTest<::testing::TestWithParam<IoMapData>>;
using CompileVulkanToSpirvTestQCOM = GlslangTest<::testing::TestWithParam<std::string>>;
using CompileVulkanToSpirv13TestQCOM = GlslangTest<::testing::TestWithParam<std::string>>;
using CompileVulkanToSpirv14TestQCOM = GlslangTest<::testing::TestWithParam<std::string>>;
using CompileVulkanToSpirvTestAMD = GlslangTest<::testing::TestWithParam<std::string>>;
using CompileVulkanToSpirvTestNV = GlslangTest<::testing::TestWithParam<std::string>>;
using CompileVulkanToSpirv14TestNV = GlslangTest<::testing::TestWithParam<std::string>>;
using CompileUpgradeTextureToSampledTextureAndDropSamplersTest = GlslangTest<::testing::TestWithParam<std::string>>;
using GlslSpirvDebugInfoTest = GlslangTest<::testing::TestWithParam<std::string>>;
using GlslNonSemanticShaderDebugInfoTest = GlslangTest<::testing::TestWithParam<std::string>>;
using GlslNonSemanticShaderDebugInfoVulkanLatestTest = GlslangTest<::testing::TestWithParam<std::string>>;
using GlslSplitBarrierEXTTest = GlslangTest<::testing::TestWithParam<std::string>>;

#if ENABLE_OPT
using CooperativeMatrixSelection = GlslangTest<::testing::TestWithParam<std::string>>;

TEST_P(CooperativeMatrixSelection, FromFile)
{
    options().optimizeSize = true;
    options().validate = false;
    loadFileCompileAndCheck(GlobalTestSettings.testRoot, GetParam(), Source::GLSL, Semantics::Vulkan,
                            glslang::EShTargetVulkan_1_1, glslang::EShTargetSpv_1_4, Target::Spv, true, "",
                            "/baseResults/", true);
}

INSTANTIATE_TEST_SUITE_P(CooperativeMatrix, CooperativeMatrixSelection,
                         ::testing::Values("spv.coopmatKHR_select.comp"),
                         FileNameAsCustomTestSuffix);
#endif

// Compiling GLSL to SPIR-V under Vulkan semantics. Expected to successfully
// generate SPIR-V.
TEST_P(CompileVulkanToSpirvTest, FromFile)
{
    loadFileCompileAndCheck(GlobalTestSettings.testRoot, GetParam(),
                            Source::GLSL, Semantics::Vulkan, glslang::EShTargetVulkan_1_0, glslang::EShTargetSpv_1_0,
                            Target::Spv);
}

TEST_P(CompileVulkanToSpirvRelaxSetBindingLimitsTest, FromFile)
{
    loadFileCompileAndCheckWithOptions(GlobalTestSettings.testRoot, GetParam(),
                                       Source::GLSL, Semantics::Vulkan,
                                       glslang::EShTargetVulkan_1_0, glslang::EShTargetSpv_1_0,
                                       Target::Spv, true, "", "/baseResults/",
                                       EShMsgRelaxSetBindingLimits);
}

// Compiling GLSL to SPIR-V under Vulkan semantics without linking. Expected to successfully generate SPIR-V.
TEST_P(CompileVulkanToSpirvTestNoLink, FromFile)
{
    options().compileOnly = true;
    // NOTE: Vulkan 1.3 is currently required to use the linkage capability
    // TODO(ncesario) make sure this is actually necessary
    loadFileCompileAndCheck(GlobalTestSettings.testRoot, GetParam(), Source::GLSL, Semantics::Vulkan,
                            glslang::EShTargetVulkan_1_3, glslang::EShTargetSpv_1_0, Target::Spv);
}

// Compiling GLSL to SPIR-V 1.4 without linking, for features that require SPIR-V 1.4.
TEST_P(CompileToSpirv14TestNoLink, FromFile)
{
    options().compileOnly = true;
    loadFileCompileAndCheck(GlobalTestSettings.testRoot, GetParam(), Source::GLSL, Semantics::Vulkan,
                            glslang::EShTargetVulkan_1_3, glslang::EShTargetSpv_1_4, Target::Spv);
}

TEST_P(CompileVulkanToSpirvDeadCodeElimTest, FromFile)
{
    loadFileCompileAndCheck(GlobalTestSettings.testRoot, GetParam(),
                            Source::GLSL, Semantics::Vulkan, glslang::EShTargetVulkan_1_0, glslang::EShTargetSpv_1_0,
                            Target::Spv);
}


TEST_P(CompileVulkan1_1ToSpirvTest, FromFile)
{
    loadFileCompileAndCheck(GlobalTestSettings.testRoot, GetParam(),
                            Source::GLSL, Semantics::Vulkan, glslang::EShTargetVulkan_1_1, glslang::EShTargetSpv_1_3,
                            Target::Spv);
}

TEST_P(CompileToSpirv14Test, FromFile)
{
    loadFileCompileAndCheck(GlobalTestSettings.testRoot, GetParam(),
                            Source::GLSL, Semantics::Vulkan, glslang::EShTargetVulkan_1_1, glslang::EShTargetSpv_1_4,
                            Target::Spv);
}

TEST_P(CompileToSpirv16Test, FromFileTargetVulkan1_3)
{
    loadFileCompileAndCheck(GlobalTestSettings.testRoot, GetParam(),
                            Source::GLSL, Semantics::Vulkan, glslang::EShTargetVulkan_1_3, glslang::EShTargetSpv_1_6,
                            Target::Spv);
}

TEST_P(CompileToSpirv16Test, FromFileTargetVulkan1_4)
{
    loadFileCompileAndCheck(GlobalTestSettings.testRoot, GetParam(),
                            Source::GLSL, Semantics::Vulkan, glslang::EShTargetVulkan_1_4, glslang::EShTargetSpv_1_6,
                            Target::Spv);
}

// Compiling GLSL to SPIR-V under OpenGL semantics. Expected to successfully
// generate SPIR-V.
TEST_P(CompileOpenGLToSpirvTest, FromFile)
{
    loadFileCompileAndCheck(GlobalTestSettings.testRoot, GetParam(),
                            Source::GLSL, Semantics::OpenGL, glslang::EShTargetVulkan_1_0, glslang::EShTargetSpv_1_0,
                            Target::Spv);
}

// GLSL-level Vulkan semantics test. Expected to error out before generating
// SPIR-V.
TEST_P(VulkanSemantics, FromFile)
{
    loadFileCompileAndCheck(GlobalTestSettings.testRoot, GetParam(),
                            Source::GLSL, Semantics::Vulkan, glslang::EShTargetVulkan_1_0, glslang::EShTargetSpv_1_0,
                            Target::Spv, false);
}

// GLSL-level Vulkan semantics test. Expected to error out before generating
// SPIR-V.
TEST_P(OpenGLSemantics, FromFile)
{
    loadFileCompileAndCheck(GlobalTestSettings.testRoot, GetParam(),
                            Source::GLSL, Semantics::OpenGL, glslang::EShTargetVulkan_1_0, glslang::EShTargetSpv_1_0,
                            Target::Spv, false);
}

// GLSL-level Vulkan semantics test that need to see the AST for validation.
TEST_P(VulkanAstSemantics, FromFile)
{
    loadFileCompileAndCheck(GlobalTestSettings.testRoot, GetParam(),
                            Source::GLSL, Semantics::Vulkan, glslang::EShTargetVulkan_1_0, glslang::EShTargetSpv_1_0,
                            Target::AST);
}

// HLSL-level Vulkan semantics tests.
TEST_P(HlslIoMap, FromFile)
{
    loadFileCompileIoMapAndCheck(GlobalTestSettings.testRoot, GetParam().fileName,
                                 Source::HLSL, Semantics::Vulkan,
                                 Target::Spv, GetParam().entryPoint,
                                 GetParam().baseSamplerBinding,
                                 GetParam().baseTextureBinding,
                                 GetParam().baseImageBinding,
                                 GetParam().baseUboBinding,
                                 GetParam().baseSsboBinding,
                                 GetParam().autoMapBindings,
                                 GetParam().flattenUniforms,
                                 GetParam().relaxSetBindingLimits);
}

// GLSL-level Vulkan semantics tests.
TEST_P(GlslIoMap, FromFile)
{
    loadFileCompileIoMapAndCheck(GlobalTestSettings.testRoot, GetParam().fileName,
                                 Source::GLSL, Semantics::Vulkan,
                                 Target::Spv, GetParam().entryPoint,
                                 GetParam().baseSamplerBinding,
                                 GetParam().baseTextureBinding,
                                 GetParam().baseImageBinding,
                                 GetParam().baseUboBinding,
                                 GetParam().baseSsboBinding,
                                 GetParam().autoMapBindings,
                                 GetParam().flattenUniforms,
                                 GetParam().relaxSetBindingLimits);
}

// Compiling GLSL to SPIR-V under Vulkan semantics (QCOM extensions enabled).
// Expected to successfully generate SPIR-V.
TEST_P(CompileVulkanToSpirvTestQCOM, FromFile)
{
    loadFileCompileAndCheck(GlobalTestSettings.testRoot, GetParam(),
                            Source::GLSL, Semantics::Vulkan, glslang::EShTargetVulkan_1_0, glslang::EShTargetSpv_1_0,
                            Target::Spv);
}

TEST_P(CompileVulkanToSpirv13TestQCOM, FromFile)
{
    loadFileCompileAndCheck(GlobalTestSettings.testRoot, GetParam(),
                            Source::GLSL, Semantics::Vulkan, glslang::EShTargetVulkan_1_1, glslang::EShTargetSpv_1_3,
                            Target::Spv);
}

TEST_P(CompileVulkanToSpirv14TestQCOM, FromFile)
{
    loadFileCompileAndCheck(GlobalTestSettings.testRoot, GetParam(),
                            Source::GLSL, Semantics::Vulkan, glslang::EShTargetVulkan_1_1, glslang::EShTargetSpv_1_4,
                            Target::Spv);
}

// Compiling GLSL to SPIR-V under Vulkan semantics (AMD extensions enabled).
// Expected to successfully generate SPIR-V.
TEST_P(CompileVulkanToSpirvTestAMD, FromFile)
{
    loadFileCompileAndCheck(GlobalTestSettings.testRoot, GetParam(),
                            Source::GLSL, Semantics::Vulkan, glslang::EShTargetVulkan_1_0, glslang::EShTargetSpv_1_0,
                            Target::Spv);
}

// Compiling GLSL to SPIR-V under Vulkan semantics (NV extensions enabled).
// Expected to successfully generate SPIR-V.
TEST_P(CompileVulkanToSpirvTestNV, FromFile)
{
    loadFileCompileAndCheck(GlobalTestSettings.testRoot, GetParam(),
                            Source::GLSL, Semantics::Vulkan, glslang::EShTargetVulkan_1_0, glslang::EShTargetSpv_1_0,
                            Target::Spv);
}

TEST_P(CompileVulkanToSpirv14TestNV, FromFile)
{
    loadFileCompileAndCheck(GlobalTestSettings.testRoot, GetParam(),
                            Source::GLSL, Semantics::Vulkan, glslang::EShTargetVulkan_1_1, glslang::EShTargetSpv_1_4,
                            Target::Spv);
}

TEST_P(CompileUpgradeTextureToSampledTextureAndDropSamplersTest, FromFile)
{
    loadCompileUpgradeTextureToSampledTextureAndDropSamplersAndCheck(GlobalTestSettings.testRoot,
                                                                     GetParam(),
                                                                     Source::GLSL,
                                                                     Semantics::Vulkan,
                                                                     Target::Spv);
}

TEST_P(GlslSpirvDebugInfoTest, FromFile)
{
    loadFileCompileAndCheck(GlobalTestSettings.testRoot, GetParam(), Source::GLSL, Semantics::Vulkan,
                            glslang::EShTargetVulkan_1_0, glslang::EShTargetSpv_1_0, Target::Spv, true, "",
                            "/baseResults/", false, true, false);
}

TEST_P(GlslNonSemanticShaderDebugInfoTest, FromFile)
{
    loadFileCompileAndCheck(GlobalTestSettings.testRoot, GetParam(), Source::GLSL, Semantics::Vulkan,
                            glslang::EShTargetVulkan_1_0, glslang::EShTargetSpv_1_0, Target::Spv, true, "",
                            "/baseResults/", false, true, true);
}

TEST_P(GlslNonSemanticShaderDebugInfoVulkanLatestTest, FromFile)
{
    loadFileCompileAndCheck(GlobalTestSettings.testRoot, GetParam(), Source::GLSL, Semantics::Vulkan,
                            glslang::EShTargetVulkan_1_4, glslang::EShTargetSpv_1_6, Target::Spv, true, "",
                            "/baseResults/", false, true, true);
}

TEST_P(GlslSplitBarrierEXTTest, FromFile)
{
    loadFileCompileAndCheck(GlobalTestSettings.testRoot, GetParam(), Source::GLSL, Semantics::Vulkan,
                            glslang::EShTargetVulkan_1_4, glslang::EShTargetSpv_1_6, Target::Spv, true, "",
                            "/baseResults/", false, true, true);
}

// clang-format off
INSTANTIATE_TEST_SUITE_P(
    Glsl, CompileVulkanToSpirvTest,
    ::testing::ValuesIn(std::vector<std::string>({
        // Test looping constructs.
        // No tests yet for making sure break and continue from a nested loop
        // goes to the innermost target.
        "spv.barrier.vert",
        "spv.do-simple.vert",
        "spv.do-while-continue-break.vert",
        "spv.for-complex-condition.vert",
        "spv.for-continue-break.vert",
        "spv.for-simple.vert",
        "spv.for-notest.vert",
        "spv.for-nobody.vert",
        "spv.while-continue-break.vert",
        "spv.while-simple.vert",
        "spv.pragma.stdgl.oob.vert",
        // vulkan-specific tests
        "rayQuery.rgen",
        "rayQuery-no-cse.rgen",
        "rayQuery-initialize.rgen",
        "rayQuery-allOps.rgen",
        "rayQuery-allOps.Error.rgen",
        "rayQuery-committed.Error.rgen",
        "rayQuery-allOps.comp",
        "rayQuery-allOps.frag",
        "rayQuery-initialization.Error.comp",
        "rayQuery-global.rgen",
        "rayQuery-types.comp",
        "rayQuery-OpConvertUToAccelerationStructureKHR.comp",
        "rayQuery-opacityMicromap.comp",
        "spv.set.vert",
        "spv.double.comp",
        "spv.100ops.frag",
        "spv.130.frag",
        "spv.140.frag",
        "spv.140.location.frag",
        "spv.140.location.vert",
        "spv.150.geom",
        "spv.150.vert",
        "spv.16bitstorage.frag",
        "spv.16bitstorage_Error.frag",
        "spv.16bitstorage-int.frag",
        "spv.16bitstorage_Error-int.frag",
        "spv.16bitstorage-uint.frag",
        "spv.16bitstorage_Error-uint.frag",
        "spv.16bitstorage-constructors.frag",
        "spv.300BuiltIns.vert",
        "spv.300layout.frag",
        "spv.300layout.vert",
        "spv.300layoutp.vert",
        "spv.310.comp",
        "spv.310.bitcast.frag",
        "spv.320.clipCullDistance.vert",
        "spv.320.clipCullDistance.frag",
        "spv.320.clipCullDistanceWarn.vert",
        "spv.330.geom",
        "spv.330.location.frag",
        "spv.330.location.vert",
        "spv.400.frag",
        "spv.400.tesc",
        "spv.400.tese",
        "spv.420.geom",
        "spv.430.frag",
        "spv.430.vert",
        "spv.440.cullDistance.vert",
        "spv.450.tesc",
        "spv.450.geom",
        "spv.450.noRedecl.tesc",
        "spv.8bitstorage-int.frag",
        "spv.8bitstorage_Error-int.frag",
        "spv.8bitstorage-uint.frag",
        "spv.8bitstorage_Error-uint.frag",
        "spv.8bitstorage-ubo.vert",
        "spv.8bitstorage-ssbo.vert",
        "spv.8bitstorage-constructors.frag",
        "spv.8bit-16bit-construction.frag",
        "spv.8bit-16bit-int-construction.frag",
        "spv.accessChain.frag",
        "spv.aggOps.frag",
        "spv.always-discard.frag",
        "spv.always-discard2.frag",
        "spv.arbPostDepthCoverage.frag",
        "spv.arbPostDepthCoverage_Error.frag",
        "spv.atomicCounter.comp",
        "spv.bitCast.frag",
        "spv.bool.vert",
        "spv.boolInBlock.frag",
        "spv.branch-return.vert",
        "spv.bufferhandle11.frag",
        "spv.bufferhandle12.frag",
        "spv.bufferhandle13.frag",
        "spv.bufferhandle14.frag",
        "spv.bufferhandle15.frag",
        "spv.bufferhandle16.frag",
        "spv.bufferhandle17_Errors.frag",
        "spv.bufferhandle18.frag",
        "spv.bufferhandle19_Errors.frag",
        "spv.bufferhandle2.frag",
        "spv.bufferhandle3_Errors.frag",
        "spv.bufferhandle4.frag",
        "spv.bufferhandle5.frag",
        "spv.bufferhandle6.frag",
        "spv.bufferhandle7.frag",
        "spv.bufferhandle8.frag",
        "spv.bufferhandle9.frag",
        "spv.bufferhandle20.frag",
        "spv.bufferhandle21.frag",
        "spv.bufferhandle22.frag",
        "spv.bufferhandle23.frag",
        "spv.bufferhandle24.frag",
        "spv.bufferhandle25.frag",
        "spv.bufferhandle26.frag",
        "spv.bufferhandle27.frag",
        "spv.bufferhandle28_Errors.frag",
        "spv.bufferhandleRuntimeArray.frag",
        "spv.bufferhandleUvec2.frag",
        "spv.bufferhandleSwizzle.frag",
        "spv.bufferhandle_Error.frag",
        "spv.bufferReferenceForwardDecl.comp",
        "spv.bufferReferenceNestedStruct.comp",
        "spv.bufferReferenceWriteonlyRvalue.frag",
        "spv.builtInXFB.vert",
        "spv.conditionalDemote.frag",
        "spv.conditionalDiscard.frag",
        "spv.constructComposite.comp",
        "spv.constStruct.vert",
        "spv.constConstruct.vert",
        "spv.controlFlowAttributes.frag",
        "spv.conversion.frag",
        "spv.dataOut.frag",
        "spv.dataOutIndirect.frag",
        "spv.dataOutIndirect.vert",
        "spv.debugPrintf.frag",
        "spv.debugPrintf_Error.frag",
        "spv.demoteDisabled.frag",
        "spv.deepRvalue.frag",
        "spv.depthOut.frag",
        "spv.depthUnchanged.frag",
        "spv.discard-dce.frag",
        "spv.doWhileLoop.frag",
        "spv.derivative.float16.frag",
        "spv.earlyReturnDiscard.frag",
        "spv.expect_assume.assumeEXT.comp",
        "spv.expect_assume.expectEXT.comp",
        "spv.expect_assume.expectEXT.exttypes.comp",
        "spv.ext.ShaderTileImage.color.frag",
        "spv.ext.ShaderTileImage.depth_stencil.frag",
        "spv.ext.ShaderTileImage.subpassinput.frag",
        "spv.ext.ShaderTileImage.typemismatch.frag",
        "spv.ext.ShaderTileImage.overlap.frag",
        "spv.ext.ShaderTileImage.wronglayout.frag",
        "spv.extPostDepthCoverage.frag",
        "spv.extPostDepthCoverage_Error.frag",
        "spv.float16convertonlyarith.comp",
        "spv.float16convertonlystorage.comp",
        "spv.flowControl.frag",
        "spv.forLoop.frag",
        "spv.forwardFun.frag",
        "spv.fp8_error.frag",
        "spv.fragmentDensity.frag",
        "spv.fragmentDensity.vert",
        "spv.fragmentDensity-es.frag",
        "spv.fragmentDensity-neg.frag",
        "spv.fsi.frag",
        "spv.fsi_Error.frag",
        "spv.fullyCovered.frag",
        "spv.functionCall.frag",
        "spv.functionControlAttributes.frag",
        "spv.functionControlAttributes.error.frag",
        "spv.functionNestedOpaque.vert",
        "spv.functionSemantics.frag",
        "spv.functionParameterTypes.frag",
        "spv.GeometryShaderPassthrough.geom",
        "spv.funcall.array.frag",
        "spv.load.bool.array.interface.block.frag",
        "spv.int_dot.frag",
        "spv.int_dot_Error.frag",
        "spv.interpOps.frag",
        "spv.int64.frag",
        "spv.intOps.vert",
        "spv.intrinsicsDebugBreak.frag",
        "spv.intrinsicsRedeclareBlockMember.error.vert",
        "spv.intrinsicsSpirvByReference.vert",
        "spv.intrinsicsSpirvDecorate.frag",
        "spv.intrinsicsSpirvDecorateId.comp",
        "spv.intrinsicsSpirvDecorateString.comp",
        "spv.intrinsicsSpirvExecutionMode.frag",
        "spv.intrinsicsSpirvExecutionModeRepeatDecls.comp",
        "spv.intrinsicsSpirvInstruction.vert",
        "spv.intrinsicsSpirvInstructionSetLiteral.comp",
        "spv.intrinsicsSpirvLiteral.vert",
        "spv.intrinsicsSpirvRequirement.error.frag",
        "spv.intrinsicsSpirvStorageClass.rchit",
        "spv.intrinsicsSpirvType.rgen",
        "spv.intrinsicsSpirvTypeLocalVar.vert",
        "spv.intrinsicsSpirvTypeSpecConstant.error.comp",
        "spv.intrinsicsSpirvTypeWithTypeSpecifier.vert",
        "spv.intrinsicsStringConstructorError.vert",
        "spv.invariantAll.vert",
        "spv.layer.tese",
        "spv.layoutNested.vert",
        "spv.layoutQualifierExpression.error.comp",
        "spv.length.frag",
        "spv.localAggregates.frag",
        "spv.loops.frag",
        "spv.loopsArtificial.frag",
        "spv.matFun.vert",
        "spv.matrix.frag",
        "spv.matrix.float16.frag",
        "spv.matrix.float64.frag",
        "spv.matrix2.frag",
        "spv.maximalReconvergence.vert",
        "spv.memoryQualifier.frag",
        "spv.merge-unreachable.frag",
        "spv.multiStruct.comp",
        "spv.multiStructFuncall.frag",
        "spv.newTexture.frag",
        "spv.noDeadDecorations.vert",
        "spv.nonSquare.vert",
        "spv.nonuniform.frag",
        "spv.nonuniform2.frag",
        "spv.nonuniform3.frag",
        "spv.nonuniform4.frag",
        "spv.nonuniform5.frag",
        "spv.noWorkgroup.comp",
        "spv.nvAtomicFp16Vec.frag",
        "spv.nv.explicittypecast.frag",
        "spv.nv.explicittypecast.error.vert",
        "spv.nullInit.comp",
        "spv.offsets.frag",
        "spv.Operations.frag",
        "spv.paramMemory.frag",
        "spv.paramMemory.420.frag",
        "spv.precision.frag",
        "spv.precisionArgs.frag",
        "spv.precisionNonESSamp.frag",
        "spv.precisionTexture.frag",
        "spv.prepost.frag",
        "spv.privateVariableTypes.frag",
        "spv.qualifiers.vert",
        "spv.sample.frag",
        "spv.sampleId.frag",
        "spv.samplePosition.frag",
        "spv.sampleMaskOverrideCoverage.frag",
        "spv.samplerRect_Error.frag",
        "spv.scalarlayout.frag",
        "spv.scalarlayoutfloat16.frag",
        "spv.shaderBallot.comp",
        "spv.shaderDrawParams.vert",
        "spv.shaderGroupVote.comp",
        "spv.shaderStencilExport.frag",
        "spv.shiftOps.frag",
        "spv.simpleFunctionCall.frag",
        "spv.simpleMat.vert",
        "spv.sparseTexture.frag",
        "spv.sparseTextureClamp.frag",
        "spv.structAssignment.frag",
        "spv.structCopy.comp",
        "spv.structDeref.frag",
        "spv.structure.frag",
        "spv.switch.frag",
        "spv.swizzle.frag",
        "spv.swizzleInversion.frag",
        "spv.test.frag",
        "spv.test.vert",
        "spv.texture.frag",
        "spv.texture.vert",
        "spv.textureBuffer.vert",
        "spv.image.frag",
        "spv.imageAtomic64.frag",
        "spv.imageAtomic64.comp",
        "spv.types.frag",
        "spv.uint.frag",
        "spv.uniformArray.frag",
        "spv.variableArrayIndex.frag",
        "spv.varyingArray.frag",
        "spv.varyingArrayIndirect.frag",
        "spv.vecMatConstruct.frag",
        "spv.voidFunction.frag",
        "spv.whileLoop.frag",
        "spv.AofA.frag",
        "spv.queryL.frag",
        "spv.separate.frag",
        "spv.shortCircuit.frag",
        "spv.pushConstant.vert",
        "spv.pushConstantAnon.vert",
        "spv.subpass.frag",
        "spv.specConstant.vert",
        "spv.specConstant.comp",
        "spv.specConstantComposite.vert",
        "spv.specConstantOperations.vert",
        "spv.specConstant.float16.comp",
        "spv.specConstant.int16.comp",
        "spv.specConstant.int8.comp",
        "spv.specConstantOp.int16.comp",
        "spv.specConstantOp.int8.comp",
        "spv.specConstantOp.float16.comp",
        "spv.specConstantOp.logical.comp",
        "spv.specConstantOp.uconvert.comp",
        // Exercise heap offset promotion with SPIR-V 1.0.
        "spv.structuredDescriptorHeap.Offset16Bit.comp",
        "spv.storageBuffer.vert",
        "spv.terminate.frag",
        "spv.subgroupUniformControlFlow.vert",
        "spv.subgroupSizeARB.frag",
        "spv.precise.tese",
        "spv.precise.tesc",
        "spv.precise.dot.vert",
        "spv.viewportindex.tese",
        "spv.volatileAtomic.comp",
        "spv.vulkan100.subgroupArithmetic.comp",
        "spv.vulkan100.subgroupPartitioned.comp",
        "spv.xfb.vert",
        "spv.xfb2.vert",
        "spv.xfb3.vert",
        "spv.xfbArrayStrideImplicit.vert",
        "spv.samplerlessTextureFunctions.frag",
        "spv.smBuiltins.vert",
        "spv.smBuiltins.frag",
        "spv.ARMCoreBuiltIns.vert",
        "spv.ARMCoreBuiltIns.frag",
        "spv.builtin.PrimitiveShadingRateEXT.vert",
        "spv.builtin.ShadingRateEXT.frag",
        "spv.fragmentShaderBarycentric3.frag",
        "spv.fragmentShaderBarycentric4.frag",
        "spv.ext.textureShadowLod.frag",
        "spv.ext.textureShadowLod.error.frag",
        "spv.ext.small_types.comp",
        "spv.floatFetch.frag",
        "spv.atomicRvalue.error.vert",
        "spv.sampledImageBlock.frag",
        "spv.multiple.var.same.const.frag",
        "spv.textureoffset_non_const.vert",
        "spv.sparsetextureoffset_non_const.vert",
        "spv.sparsetextureoffset_non_const_fail.vert",
        "spv.tensorARM.access_qualifiers.comp",
        "spv.tensorARM.all_accesses.comp",
        "spv.tensorARM.array.comp",
        "spv.tensorARM.declare.comp",
        "spv.tensorARM.frag",
        "spv.tensorARM.invalid_access.comp",
        "spv.tensorARM.invalid_declare.comp",
        "spv.tensorARM.invalid_operands.comp",
        "spv.tensorARM.invalid_params.comp",
        "spv.tensorARM.invalid_size.comp",
        "spv.tensorARM.invalid_tensor_type.comp",
        "spv.tensorARM.params.comp",
        "spv.tensorARM.read.comp",
        "spv.tensorARM.size.comp",
        "spv.tensorARM.unrequested_extension_types.comp",
        "spv.no_input_attachment_index.frag",
        "spv.no_input_attachment_index_fail.frag",
        "spv.no_input_attachment_index_fail_2.frag",
        "spv.no_input_attachment_index_fail_3.frag",
    })),
    FileNameAsCustomTestSuffix
);

INSTANTIATE_TEST_SUITE_P(
    Glsl, CompileVulkanToSpirvRelaxSetBindingLimitsTest,
    ::testing::ValuesIn(std::vector<std::string>({
        "spv.relaxSetBindingLimits.frag",
        "spv.relaxSetBindingLimits.negative.error.frag",
    })),
    FileNameAsCustomTestSuffix
);

INSTANTIATE_TEST_SUITE_P(
    Glsl, CompileVulkanToSpirvTestNoLink,
    ::testing::ValuesIn(std::vector<std::string>({
        "spv.exportFunctions.comp",
    })),
    FileNameAsCustomTestSuffix
);

INSTANTIATE_TEST_SUITE_P(
    Glsl, CompileToSpirv14TestNoLink,
    ::testing::ValuesIn(std::vector<std::string>({
        "spv.WorkgroupMemoryExplicitLayout.NoLink.comp",
    })),
    FileNameAsCustomTestSuffix
);

// Cases with deliberately unreachable code.
// By default the compiler will aggressively eliminate
// unreachable merges and continues.
INSTANTIATE_TEST_SUITE_P(
    GlslWithDeadCode, CompileVulkanToSpirvDeadCodeElimTest,
    ::testing::ValuesIn(std::vector<std::string>({
        "spv.dead-after-continue.vert",
        "spv.dead-after-discard.frag",
        "spv.dead-after-return.vert",
        "spv.dead-after-loop-break.vert",
        "spv.dead-after-switch-break.vert",
        "spv.dead-complex-continue-after-return.vert",
        "spv.dead-complex-merge-after-return.vert",
    })),
    FileNameAsCustomTestSuffix
);

// clang-format off
INSTANTIATE_TEST_SUITE_P(
    Glsl, CompileVulkan1_1ToSpirvTest,
    ::testing::ValuesIn(std::vector<std::string>({
        "spv.amdx.multiLevelAccelerationStructure.spirv13.Error.comp",
        "spv.1.3.8bitstorage-ubo.vert",
        "spv.1.3.8bitstorage-ssbo.vert",
        "spv.1.3.coopmat.comp",
        "spv.deviceGroup.frag",
        "spv.drawParams.vert",
        "spv.int8.frag",
        "spv.vulkan110.int16.frag",
        "spv.int32.frag",
        "spv.bitops.int8int16.frag",
        "spv.explicittypes.frag",
        "spv.halfBitsToInt16.frag",
        "spv.float16NoRelaxed.vert",
        "spv.float32.frag",
        "spv.float64.frag",
        "spv.bufferReference.memoryModel.block.comp",
        "spv.bufferReference.memoryModel.unqualified.comp",
        "spv.bufferReference.memoryModel.volatile.comp",
        "spv.memoryQualifier.incdec.comp",
        "spv.memoryQualifier.swizzleOut.comp",
        "spv.memoryQualifier.swizzleReference.comp",
        "spv.memoryScopeSemantics.comp",
        "spv.memoryScopeSemantics_Error.comp",
        "spv.memoryScopeSemantics.nonConstArg.comp",
        "spv.splitBarrierMemoryScopeSemantics.comp",
        "spv.splitBarrierArriveMemoryScopeSemantics_Error1.comp",
        "spv.splitBarrierArriveMemoryScopeSemantics_Error2.comp",
        "spv.splitBarrierArriveMemoryScopeSemantics_Error3.comp",
        "spv.splitBarrierWaitMemoryScopeSemantics_Error1.comp",
        "spv.splitBarrierWaitMemoryScopeSemantics_Error2.comp",
        "spv.splitBarrierWaitMemoryScopeSemantics_Error3.comp",
        "spv.multiView.frag",
        "spv.queueFamilyScope.comp",
        "spv.RayGenShader11.rgen",
        "spv.subgroup.frag",
        "spv.subgroup.geom",
        "spv.subgroup.tesc",
        "spv.subgroup.tese",
        "spv.subgroup.vert",
        "spv.subgroupArithmetic.comp",
        "spv.subgroupBasic.comp",
        "spv.subgroupBallot.comp",
        "spv.subgroupBallotNeg.comp",
        "spv.subgroupClustered.comp",
        "spv.subgroupClusteredNeg.comp",
        "spv.subgroupPartitioned.comp",
        "spv.subgroupRotate.comp",
        "spv.subgroupShuffle.comp",
        "spv.subgroupShuffleRelative.comp",
        "spv.subgroupQuad.comp",
        "spv.subgroupVote.comp",
        "spv.subgroupExtendedTypesArithmetic.comp",
        "spv.subgroupExtendedTypesArithmeticNeg.comp",
        "spv.subgroupExtendedTypesBallot.comp",
        "spv.subgroupExtendedTypesBallotNeg.comp",
        "spv.subgroupExtendedTypesClustered.comp",
        "spv.subgroupExtendedTypesClusteredNeg.comp",
        "spv.subgroupExtendedTypesPartitioned.comp",
        "spv.subgroupExtendedTypesPartitionedNeg.comp",
        "spv.subgroupExtendedTypesRotate.comp",
        "spv.subgroupExtendedTypesRotateNeg.comp",
        "spv.subgroupExtendedTypesShuffle.comp",
        "spv.subgroupExtendedTypesShuffleNeg.comp",
        "spv.subgroupExtendedTypesShuffleRelative.comp",
        "spv.subgroupExtendedTypesShuffleRelativeNeg.comp",
        "spv.subgroupExtendedTypesQuad.comp",
        "spv.subgroupExtendedTypesQuadNeg.comp",
        "spv.subgroupExtendedTypesVote.comp",
        "spv.subgroupExtendedTypesVoteNeg.comp",
        "spv.vulkan110.storageBuffer.vert",
        "spv.texture_implicit.comp",
        "spv.es320.texture.comp",

        // These tests use the Vulkan memory model.
        "spv.bfloat16.comp",
        "spv.bfloat16_error.comp",
        "spv.bfloat16_error.frag",
        "spv.bufferhandle1.frag",
        "spv.bufferhandle10.frag",
        "spv.coopmat.comp",
        "spv.coopmat_Error.comp",
        "spv.coopmatKHR.comp",
        "spv.coopmat_armlayout.comp",
        "spv.coopmatKHR_arithmetic.comp",
        "spv.coopmatKHR_arithmeticError.comp",
        "spv.coopmatKHR_Error.comp",
        "spv.coopmatKHR_constructor.comp",
        "spv.coopmatKHR_constructorError.comp",
        "spv.coopmatKHR_matmuladd_Error.comp",
        "spv.coopmatKHR_layoutError.comp",
        "spv.coopvec.comp",
        "spv.coopvec2.comp",
        "spv.coopvecloadstore.comp",
        "spv.coopvec_Error.comp",
        "spv.coopvecloadstore_Error.comp",
        "spv.coopvecStoreLocal.comp",
        "spv.coopvecTraining.comp",
        "spv.coopvecTraining_Error.comp",
        "spv.coopvecBuiltinsConst.comp",
        "spv.typeParameterStruct_Error.comp",
        "spv.intcoopmat.comp",
        "spv.intrinsicsInteractWithCoopMat.comp",
        "spv.longVector.comp",
        "spv.longVectorLiteral234.comp",
        "spv.longVectorLength.comp",
        "spv.longVectorArrayLength.comp",
        "spv.longVectorFixedArrayLength.comp",
        "spv.longVectorMatMul.comp",
        "spv.longVectorNotReserved.comp",
        "spv.longVectorSpecConst.comp",
        "spv.longVectorOperators.comp",
        "spv.longVectorBadParams.decls.comp",
        "spv.longVectorBadParams.constructors.comp",
        "spv.longVectorBadParams.constructors.as.type.comp",
        "spv.longVectorBadParams.index.comp",
        "spv.longVectorBadParams.mixedShape.comp",
        "spv.longVectorBuiltins.comp",
        "spv.longVectorBuiltinsfp16.comp",
        "spv.longVectorBuiltinsfp64.comp",
        "spv.longVectorBuiltinsint8.comp",
        "spv.longVectorBuiltinsint16.comp",
        "spv.longVectorBuiltinsint32.comp",
        "spv.longVectorBuiltinsint64.comp",
        "spv.longVectorBuiltinsuint8.comp",
        "spv.longVectorBuiltinsuint16.comp",
        "spv.longVectorBuiltinsuint32.comp",
        "spv.longVectorBuiltinsuint64.comp",
        "spv.longVectorBuiltinsBitcast.comp",
        "spv.longVectorBuiltinsError.comp",
        "spv.longVectorBuiltinsSpecConst.comp",
        "spv.longVectorBuiltinsSpecConstint32.comp",
        "spv.longVectorBuiltinsConst.comp",
        "spv.longVectorBuiltinsSubgroup.comp",
        "spv.longVectorBuiltins.frag",
        "spv.longVectorStorage.comp",
        "spv.replicate.comp",
        "spv.replicatespec.comp",
        "spv.atomicAdd.bufferReference.comp",
        "spv.nontemporalbuffer.frag",
        "spv.nontemporalswizzle.frag",
        "spv.atomicFloat.comp",
        "spv.qcom.multiple_wait_queues.comp",
    })),
    FileNameAsCustomTestSuffix
);

// clang-format off
INSTANTIATE_TEST_SUITE_P(
    Glsl, CompileToSpirv14Test,
    ::testing::ValuesIn(std::vector<std::string>({
        "spv.bufferReference.memoryModel.shadercall.rgen",
        "spv.1.4.LoopControl.frag",
        "spv.1.4.NonWritable.frag",
        "spv.1.4.OpEntryPoint.frag",
        "spv.1.4.OpEntryPoint.opaqueParams.vert",
        "spv.1.4.OpSelect.frag",
        "spv.1.4.OpCopyLogical.comp",
        "spv.1.4.OpCopyLogicalBool.comp",
        "spv.1.4.OpCopyLogical.funcall.frag",
        "spv.1.4.funcall.array.frag",
        "spv.1.4.load.bool.array.interface.block.frag",
        "spv.1.4.image.frag",
        "spv.1.4.sparseTexture.frag",
        "spv.1.4.texture.frag",
        "spv.1.4.constructComposite.comp",
        "rayQuery-opacityMicromapRayQueryMode.comp",
        "rayQuery-opacityMicromapRayQueryMode.rgen",
        "rayQuery-opacityMicromapRayQueryModeDefault.comp",
        "rayQuery-opacityMicromapRayQueryModeRead.comp",
        "rayQuery-opacityMicromapRayQueryModeTrue.comp",
        "rayQuery-opacityMicromapRayQueryModeForce2State.comp",
        "rayQuery-opacityMicromapRayQueryMode.Error.comp",
        "rayQuery-opacityMicromapRayQueryModeNonConst.Error.comp",
        "spv.amdx.mlas.rchit",
        "spv.amdx.mlas.comp",
        "spv.amdx.multiLevelAccelerationStructure.rchit",
        "spv.amdx.multiLevelAccelerationStructure.rahit",
        "spv.amdx.multiLevelAccelerationStructure.rint",
        "spv.amdx.multiLevelAccelerationStructure.comp",
        "spv.amdx.multiLevelAccelerationStructure.Error.rchit",
        "spv.amdx.multiLevelAccelerationStructure.Error.rgen",
        "spv.amdx.multiLevelAccelerationStructure.Error.comp",
        "spv.ext.AnyHitShader.rahit",
        "spv.ext.AnyHitShader_Errors.rahit",
        "spv.ext.ClosestHitShader.rchit",
        "spv.ext.ClosestHitShader_Subgroup.rchit",
        "spv.ext.ClosestHitShader_Errors.rchit",
        "spv.ext.IntersectShader.rint",
        "spv.ext.IntersectShader_Errors.rint",
        "spv.ext.MissShader.rmiss",
        "spv.ext.MissShader_Errors.rmiss",
        "spv.ext.RayPrimCull_Errors.rgen",
        "spv.ext.RayCallable.rcall",
        "spv.ext.RayCallable_Errors.rcall",
        "spv.ext.RayConstants.rgen",
        "spv.ext.RayGenShader.rgen",
        "spv.ext.RayGenShader_Errors.rgen",
        "spv.ext.RayGenShader11.rgen",
        "spv.ext.RayGenShaderArray.rgen",
        "spv.ext.RayGenSBTlayout.rgen",
        "spv.ext.RayGenSBTlayout140.rgen",
        "spv.ext.RayGenSBTlayout430.rgen",
        "spv.ext.RayGenSBTlayoutscalar.rgen",
        "spv.ext.World3x4.rahit",
        "spv.ext.AccelDecl.frag",
        "spv.ext.RayQueryDecl.frag",

        // SPV_KHR_workgroup_memory_explicit_layout depends on SPIR-V 1.4.
        "spv.WorkgroupMemoryExplicitLayout.SingleBlock.comp",
        "spv.WorkgroupMemoryExplicitLayout.MultiBlock.comp",
        "spv.WorkgroupMemoryExplicitLayout.8BitAccess.comp",
        "spv.WorkgroupMemoryExplicitLayout.16BitAccess.comp",
        "spv.WorkgroupMemoryExplicitLayout.NonBlock.comp",
        "spv.WorkgroupMemoryExplicitLayout.MixBlockNonBlock_Errors.comp",
        "spv.WorkgroupMemoryExplicitLayout.std140.comp",
        "spv.WorkgroupMemoryExplicitLayout.std430.comp",
        "spv.WorkgroupMemoryExplicitLayout.scalar.comp",
        "spv.khrComputeShaderDerivatives.comp",
        "spv.khrComputeShaderDerivatives2.comp",
        "spv.khrComputeShaderDerivativesLayoutOrder.comp",

        // SPV_EXT_mesh_shader
        "spv.ext.meshShaderBuiltins.mesh",
        "spv.ext.meshShaderBuiltinsShadingRate.mesh",
        "spv.ext.meshShaderOutputRead.error.mesh",
        "spv.ext.meshShaderRedeclBuiltins.mesh",
        "spv.ext.meshShaderTaskMem.mesh",
        "spv.ext.meshShaderUserDefined.mesh",
        "spv.ext.meshTaskShader.task",
        "spv.atomiAddEXT.error.mesh",
        "spv.ext.meshTaskPayloadNoVariable.error.task",
        "spv.atomiAddEXT.task",
        "spv.460.subgroupEXT.task",
        "spv.460.subgroupEXT.mesh",
        "spv.computeShaderDerivatives.mesh",
        "spv.khrComputeShaderDerivatives.task",
        "spv.khrComputeShaderDerivatives.mesh",

        // SPV_NV_shader_execution_reorder

        "spv.nv.hitobject-errors.rgen",
        "spv.nv.hitobject-allops.rgen",
        "spv.nv.hitobject-allops.rchit",
        "spv.nv.hitobject-allops.rmiss",
        "spv.nv.hitobject-time.rgen",
        "spv.nv.hitobject-interaction-errors.rgen",

        // SPV_EXT_shader_execution_reorder

        "spv.ext.hitobject-errors.rgen",
        "spv.ext.hitobject-allops.rgen",
        "spv.ext.hitobject-allops.rchit",
        "spv.ext.hitobject-allops.rmiss",
        "spv.ext.hitobject-time.rgen",
        "spv.ext.hitobject-positions.rchit",
        "spv.ext.hitobject-interaction-errors.rgen",

        // SPV_NV_displacement_micromap

        "spv.nv.dmm-allops.rgen",
        "spv.nv.dmm-allops.rchit",
        "spv.nv.dmm-allops.rahit",
        "spv.nv.dmm-allops.mesh",
        "spv.nv.dmm-allops.comp",

        // SPV_NV_cluster_acceleration_structure
        "spv.nv.cluster-allops.rgen",
        "spv.nv.cluster-allops.rchit",
        "spv.nv.cluster-allops.rmiss",
        "spv.nv.cluster-allops.rahit",
        "spv.nv.cluster-allops.frag",

        // SPV_NV_linear_swept_spheres

        "spv.nv.lss-allops.rgen",
        "spv.nv.lss-allops.rchit",
        "spv.nv.lss-allops.rmiss",
        "spv.nv.lss-allops.frag",
        "spv.nv.lss-spheregeomcap.rgen",
        "spv.nv.lss-lssgeomcap.rgen",

        // SPV_EXT_descriptor_heap

        "spv.descriptorHeap.AtomicImage.comp",
        "spv.descriptorHeap.AtomicImage.error.comp",
        "spv.descriptorHeap.Buffer.comp",
        "spv.descriptorHeap.BufferStruct.comp",
        "spv.descriptorHeap.BufferQualifiers.frag",
        "spv.descriptorHeap.CombinedSampler.error.frag",
        "spv.descriptorHeap.ImageQualifiers.frag",
        "spv.descriptorHeap.SpecArray.comp",
        "spv.descriptorHeap.Stride.comp",
        "spv.descriptorHeap.DebugPrintf.comp",
        "spv.descriptorHeap.HeapNotArray.error.comp",
        "spv.descriptorHeap.HeapStrideNotHeap.error.comp",
        "spv.descriptorHeap.HeapStrideNotPow2.error.comp",
        "spv.descriptorHeap.PushConstant.comp",
        "spv.descriptorHeap.SwizzleStore.comp",
        "spv.tensorARM.descriptorHeap.comp",
        "spv.descriptorHeap.valid.frag",
        "spv.descriptorHeap.heaps.frag",
        "spv.descriptorHeap.nonuniform.frag",
        "spv.descriptorHeap.es.frag",
        "spv.descriptorHeap.UnsizedES.error.frag",

        // SPV_EXT_structured_descriptor_heap
        "spv.structuredDescriptorHeap.AccelerationStructure.comp",
        "spv.structuredDescriptorHeap.Buffer.comp",
        "spv.structuredDescriptorHeap.Uniform.comp",
        "spv.structuredDescriptorHeap.ConstantFolding.comp",
        "spv.structuredDescriptorHeap.ConstantFoldingSpec.comp",
        "spv.structuredDescriptorHeap.DescHeapAccessChainInfo.frag",
        "spv.structuredDescriptorHeap.DescriptorSize.comp",
        "spv.structuredDescriptorHeap.LayoutPacking.comp",
        "spv.structuredDescriptorHeap.LayoutQualifiers.comp",
        "spv.structuredDescriptorHeap.MemberOffset.comp",
        "spv.structuredDescriptorHeap.MemberOffset.error.comp",
        "spv.structuredDescriptorHeap.ReadOnly.comp",
        "spv.structuredDescriptorHeap.ReadOnly.error.comp",
        "spv.structuredDescriptorHeap.RuntimeArrayResource.vert",
        "spv.structuredDescriptorHeap.RuntimeArrayResource.error.vert",
        "spv.structuredDescriptorHeap.RuntimeArraySampler.frag",
        "spv.structuredDescriptorHeap.RuntimeArraySampler.error.frag",
        "spv.structuredDescriptorHeap.SamplerOffset.error.comp",
        "spv.structuredDescriptorHeap.es.frag",
        "spv.structuredDescriptorHeap.UnsizedES.error.frag",
        "spv.structuredDescriptorHeap.Offset.comp",
        "spv.structuredDescriptorHeap.OffsetConstant.comp",
        "spv.structuredDescriptorHeap.OffsetSpecConstant.comp",

        // Reads non-descriptor data from the heap, which SPV_EXT_descriptor_heap
        // does not allow (VUID-StandaloneSpirv-ResourceHeapEXT-13744), so these
        // fail validation until the KHR version is supported
        "spv.structuredDescriptorHeap.khr.Uniform.comp",
        "spv.structuredDescriptorHeap.khr.BufferReference.comp",
        "spv.structuredDescriptorHeap.khr.DescriptorSize.comp",
        "spv.structuredDescriptorHeap.khr.LayoutQualifiers.comp",
        "spv.structuredDescriptorHeap.khr.ReadOnly.comp",
        "spv.structuredDescriptorHeap.khr.es.frag",
        "spv.structuredDescriptorHeap.khr.MatrixLayout.comp",
        "spv.structuredDescriptorHeap.khr.OffsetSpecConstant.comp",

        // SPV_KHR_abort
        "spv.shader.abort.comp",
        "spv.shader.abort.matrix_param.comp",
        "spv.shader.abort.args.none.comp",
        "spv.shader.abort.args.int.comp",
        "spv.shader.abort.args.uint.comp",
        "spv.shader.abort.args.float.comp",
        "spv.shader.abort.args.int2.comp",
        "spv.shader.abort.args.mixed3.comp",
        "spv.shader.abort.args.mixed8.comp",
        "spv.shader.abort.args.excess.comp",
        "spv.shader.abort.args.constants.comp",
        "spv.shader.abort.args.macro.comp",
        "spv.shader.abort.args.vec2.comp",
        "spv.shader.abort.args.vec3.comp",
        "spv.shader.abort.args.vec4.comp",
        "spv.shader.abort.args.ivec.comp",
        "spv.shader.abort.args.uvec.comp",
        "spv.shader.abort.args.vec_mixed.comp",
        "spv.shader.abort.args.bool.comp",
        "spv.shader.abort.args.scalar_layout.comp",
        "spv.shader.abort.type.int8.comp",
        "spv.shader.abort.type.int16.comp",
        "spv.shader.abort.type.int64.comp",
        "spv.shader.abort.type.float16.comp",
        "spv.shader.abort.type.float64.comp",
        "spv.shader.abort.type.matrix.comp",
        "spv.shader.abort.type.array.comp",
        "spv.shader.abort.type.struct.comp",
        "spv.shader.abort.type.buffer_reference.comp",
        "spv.shader.abort.format_Error.comp",
        "spv.shader.abort.args.type_Error.comp",
    })),
    FileNameAsCustomTestSuffix
);

// clang-format off
INSTANTIATE_TEST_SUITE_P(
    Glsl, CompileToSpirv16Test,
    ::testing::ValuesIn(std::vector<std::string>({
        "spv.1.6.conditionalDiscard.frag",
        "spv.1.6.helperInvocation.frag",
        "spv.1.6.helperInvocation.memmodel.frag",
        "spv.1.6.specConstant.comp",
        "spv.intrinsicsSpirvExecutionModeId.comp",
        "spv.1.6.samplerBuffer.frag",
        "spv.1.6.separate.frag",
        "spv.1.6.quad.frag",
        "spv.64bit_indexing.comp",
        "spv.64bit_indexing_error.comp",
        "spv.coopmatmaint1.comp",
        "spv.coopmatmaint1_error.comp",
        "spv.coopmat2_constructor.comp",
        "spv.coopmat2_error.comp",
        "spv.coopmat2_perelement_error.comp",
        "spv.coopmat2_tensor.comp",
        "spv.coopmat2_tensor_error.comp",
        "spv.coopmat2_decode_vector.comp",
        "spv.coopmat2_decode_vector_b.comp",
        "spv.coopmat2_decode_vector_error.comp",
        "spv.1.6.nontemporalimage.frag",
        "spv.noexplicitlayout.comp",
        "spv.floate4m3.comp",
        "spv.floate4m3.const.comp",
        "spv.floate4m3_error.comp",
        "spv.floate4m3.saturatedConvert.error.comp",
        "spv.floate5m2.comp",
        "spv.floate5m2.const.comp",
        "spv.floate5m2_error.comp",
        "spv.promote_uint32_indices.comp",
        "spv.floate2m1.comp",
        "spv.floate2m1.const.comp",
        "spv.floate3m2.comp",
        "spv.floate3m2.const.comp",
        "spv.floate2m3.comp",
        "spv.floate2m3.const.comp",
        "spv.floatue8m0.comp",
        "spv.floatue8m0.const.comp",
        "spv.floatmxint8.comp",
        "spv.floatmxint8.const.comp",
        "spv.floatocperrors.comp",
        "spv.floatocperrors.vert",
    })),
    FileNameAsCustomTestSuffix
);


// clang-format off
INSTANTIATE_TEST_SUITE_P(
    Hlsl, HlslIoMap,
    ::testing::ValuesIn(std::vector<IoMapData>{
        { "spv.register.autoassign.frag", "main_ep", 5, 10, 0, 20, 30, true, false, false },
        { "spv.register.noautoassign.frag", "main_ep", 5, 10, 0, 15, 30, false, false, false },
        { "spv.register.autoassign-2.frag", "main", 5, 10, 0, 15, 30, true, true, false },
        { "spv.register.subpass.frag", "main", 0, 20, 0, 0, 0, true, true, false },
        { "spv.buffer.autoassign.frag", "main", 5, 10, 0, 15, 30, true, true, false },
        { "spv.ssbo.autoassign.frag", "main", 5, 10, 0, 15, 30, true, true, false },
        { "spv.ssboAlias.frag", "main", 0, 0, 0, 0, 83, true, false, false },
        { "spv.rw.autoassign.frag", "main", 5, 10, 20, 15, 30, true, true, false },
        { "spv.register.autoassign.rangetest.frag", "main",
                glslang::TQualifier::layoutBindingEnd-2,
                glslang::TQualifier::layoutBindingEnd+5,
                0, 20, 30, true, false, false },
    }),
    FileNameAsCustomTestSuffixIoMap
);

// clang-format off
INSTANTIATE_TEST_SUITE_P(
    Hlsl, GlslIoMap,
    ::testing::ValuesIn(std::vector<IoMapData>{
        { "spv.glsl.register.autoassign.frag", "main", 5, 10, 0, 20, 30, true, false, false },
        { "spv.glsl.register.noautoassign.frag", "main", 5, 10, 0, 15, 30, false, false, false },
        { "spv.glsl.register.autoassign.relaxSetBindingLimits.frag", "main",
                70000, 70001, 0, 20, 30, true, false, true },
    }),
    FileNameAsCustomTestSuffixIoMap
);

// clang-format off
INSTANTIATE_TEST_SUITE_P(
    Glsl, CompileOpenGLToSpirvTest,
    ::testing::ValuesIn(std::vector<std::string>({
        "glspv.400.frag",
        "glspv.floatFetch.frag",
        "glspv.image.frag",
        "glspv.memoryQualifier.frag",
        "glspv.newTexture.frag",
        "glspv.sparseTexture.frag",
        "glspv.sparseTextureClamp.frag",
        "spv.330.location.opengl.frag",
        "spv.460.frag",
        "spv.460.vert",
        "spv.460.comp",
        "spv.atomic.comp",
        "spv.atomicFloat_Error.comp",
        "spv.glFragColor.frag",
        "spv.rankShift.comp",
        "spv.specConst.vert",
        "spv.specTexture.frag",
        "spv.OVR_multiview.vert",
        "spv.uniformInitializer.frag",
        "spv.uniformInitializerSpecConstant.frag",
        "spv.uniformInitializerStruct.frag",
        "spv.viewportArray2.perVertex.tesc",
        "spv.viewportArray2.perVertex.noext.tesc",
        "spv.viewportArray2.perVertex.notRequested.tesc",
        "spv.xfbOffsetOnBlockMembersAssignment.vert",
        "spv.xfbOffsetOnStructMembersAssignment.vert",
        "spv.xfbOverlapOffsetCheckWithBlockAndMember.vert",
        "spv.xfbStrideJustOnce.vert",
    })),
    FileNameAsCustomTestSuffix
);

INSTANTIATE_TEST_SUITE_P(
    Glsl, VulkanSemantics,
    ::testing::ValuesIn(std::vector<std::string>({
        "vulkan.frag",
        "vulkan.vert",
        "vulkan.comp",
        "samplerlessTextureFunctions.frag",
        "spv.intrinsicsFakeEnable.vert",
        "spv.specConstArrayCheck.vert",
        "spv.khrComputeShaderDerivativesMissingLayout.comp",
        "spv.khrComputeShaderDerivativesNoLayout.comp",
        "spv.khrComputeShaderDerivativesBoth.comp",
        "spv.khrComputeShaderDerivativesBadSize.comp",
        "spv.viewportArray2.perVertex.vulkan.tesc",
    })),
    FileNameAsCustomTestSuffix
);

INSTANTIATE_TEST_SUITE_P(
    Glsl, OpenGLSemantics,
    ::testing::ValuesIn(std::vector<std::string>({
        "glspv.esversion.vert",
        "glspv.version.frag",
        "glspv.version.vert",
        "glspv.frag",
        "glspv.vert",
    })),
    FileNameAsCustomTestSuffix
);

INSTANTIATE_TEST_SUITE_P(
    Glsl, VulkanAstSemantics,
    ::testing::ValuesIn(std::vector<std::string>({
        "vulkan.ast.vert",
    })),
    FileNameAsCustomTestSuffix
);

INSTANTIATE_TEST_SUITE_P(
    Glsl, CompileVulkanToSpirvTestQCOM,
    ::testing::ValuesIn(std::vector<std::string>({
        "spv.qcom.tileShading.0.comp",
        "spv.qcom.tileShading.1.comp",
        "spv.qcom.es.tileShading.0.comp",
        "spv.qcom.es.tileShading.1.comp",
        "spv.qcom.es.tileShading.2.comp",
        "spv.qcom.tileShading.0.frag",
        "spv.qcom.tileShading.1.frag",
        "spv.qcom.es.tileShading.0.frag",
        "spv.qcom.es.tileShading.1.frag",
    })),
    FileNameAsCustomTestSuffix
);

INSTANTIATE_TEST_SUITE_P(
    Glsl, CompileVulkanToSpirv13TestQCOM,
    ::testing::ValuesIn(std::vector<std::string>({
        "spv.qcom.coopmatConversion.1.comp",
        "spv.qcom.coopmatConversion.2.comp",
    })),
    FileNameAsCustomTestSuffix
);

INSTANTIATE_TEST_SUITE_P(
    Glsl, CompileVulkanToSpirv14TestQCOM,
    ::testing::ValuesIn(std::vector<std::string>({
        "spv.tpipSampleWeighted.frag",
        "spv.tpipBoxFilter.frag",
        "spv.tpipBlockMatchSSD.frag",
        "spv.tpipBlockMatchSAD.frag",
        "spv.tpipTextureArrays.frag",
        "spv.tpipBlockMatchGatherSAD.frag",
        "spv.tpipBlockMatchGatherSSD.frag",
        "spv.tpipBlockMatchWindowSAD.frag",
        "spv.tpipBlockMatchWindowSSD.frag",
        "spv.qcom.textureGather.vert",
        "spv.qcom.textureGather.frag",
        "spv.qcom.es.textureGather.vert",
        "spv.qcom.es.textureGather.frag",
})),
FileNameAsCustomTestSuffix
);

INSTANTIATE_TEST_SUITE_P(
    Glsl, CompileVulkanToSpirvTestAMD,
    ::testing::ValuesIn(std::vector<std::string>({
        "spv.16bitxfb.vert",
        "spv.float16.frag",
        "spv.float16Fetch.frag",
        "spv.gcnShaderBallotAMD.comp",
        "spv.imageLoadStoreLod.frag",
        "spv.int16.frag",
        "spv.int16.amd.frag",
        "spv.shaderBallotAMD.comp",
        "spv.shaderFragMaskAMD.frag",
        "spv.textureGatherBiasLod.frag",
    })),
    FileNameAsCustomTestSuffix
);

INSTANTIATE_TEST_SUITE_P(
    Glsl, CompileVulkanToSpirvTestNV,
    ::testing::ValuesIn(std::vector<std::string>({
    "spv.sampleMaskOverrideCoverage.frag",
    "spv.GeometryShaderPassthrough.geom",
    "spv.viewportArray2.vert",
    "spv.viewportArray2.tesc",
    "spv.stereoViewRendering.vert",
    "spv.stereoViewRendering.tesc",
    "spv.multiviewPerViewAttributes.vert",
    "spv.multiviewPerViewAttributes.tesc",
    "spv.atomicInt64.comp",
    "spv.atomicStoreInt64.comp",
    "spv.shadingRate.frag",
    "spv.RayGenShader.rgen",
    "spv.RayGenShaderArray.rgen",
    "spv.RayGenShader_Errors.rgen",
    "spv.RayConstants.rgen",
    "spv.IntersectShader.rint",
    "spv.IntersectShader_Errors.rint",
    "spv.AnyHitShader.rahit",
    "spv.AnyHitShader_Errors.rahit",
    "spv.ClosestHitShader.rchit",
    "spv.ClosestHitShader_Errors.rchit",
    "spv.MissShader.rmiss",
    "spv.MissShader_Errors.rmiss",
    "spv.RayCallable.rcall",
    "spv.RayCallable_Errors.rcall",
    "spv.fragmentShaderBarycentric.frag",
    "spv.fragmentShaderBarycentric2.frag",
    "spv.computeShaderDerivatives.comp",
    "spv.computeShaderDerivatives2.comp",
    "spv.computeShaderDerivativesNoLayout.comp",
    "spv.computeShaderDerivativesSpec.comp",
    "spv.computeShaderDerivativesSpec2.comp",
    "spv.shaderImageFootprint.frag",
    "spv.shaderImageFootprintIntSamplers.frag",
    "spv.meshShaderBuiltins.mesh",
    "spv.meshShaderUserDefined.mesh",
    "spv.meshShaderPerViewBuiltins.mesh",
    "spv.meshShaderPerViewUserDefined.mesh",
    "spv.meshShaderPerView_Errors.mesh",
    "spv.meshShaderSharedMem.mesh",
    "spv.meshShaderTaskMem.mesh",
    "spv.320.meshShaderUserDefined.mesh",
    "spv.meshShaderRedeclBuiltins.mesh",
    "spv.meshShaderRedeclPerViewBuiltins.mesh",
    "spv.meshTaskShader.task",
    "spv.perprimitiveNV.frag",
    "spv.nvgpushader5.frag",
    "spv.pushConstantBank.vert",
})),
FileNameAsCustomTestSuffix
);

INSTANTIATE_TEST_SUITE_P(
    Glsl, CompileVulkanToSpirv14TestNV,
    ::testing::ValuesIn(std::vector<std::string>({
    "spv.RayGenShaderMotion.rgen",
    "spv.RayGenShaderMotion_Errors.rgen",
    "spv.IntersectShaderMotion.rint",
    "spv.AnyHitShaderMotion.rahit",
    "spv.ClosestHitShaderMotion.rchit",
    "spv.MissShaderMotion.rmiss",
})),
FileNameAsCustomTestSuffix
);

INSTANTIATE_TEST_SUITE_P(
    Glsl, CompileUpgradeTextureToSampledTextureAndDropSamplersTest,
    ::testing::ValuesIn(std::vector<std::string>({
      "spv.texture.sampler.transform.frag",
    })),
    FileNameAsCustomTestSuffix
);

INSTANTIATE_TEST_SUITE_P(
    Glsl, GlslSpirvDebugInfoTest,
    ::testing::ValuesIn(std::vector<std::string>({
        "spv.pp.line.frag",
    })),
    FileNameAsCustomTestSuffix
);

INSTANTIATE_TEST_SUITE_P(
    Glsl, GlslNonSemanticShaderDebugInfoTest,
    ::testing::ValuesIn(std::vector<std::string>({
        "spv.debuginfo.glsl.vert",
        "spv.debuginfo.glsl.frag",
        "spv.debuginfo.glsl.comp",
        "spv.debuginfo.glsl.geom",
        "spv.debuginfo.glsl.tesc",
        "spv.debuginfo.glsl.tese",
        "spv.debuginfo.bufferref.glsl.frag",
        "spv.debuginfo.const_params.glsl.comp",
        "spv.debuginfo.scalar_types.glsl.frag",
        "spv.debuginfo.include.glsl.frag",
        "spv.debuginfo.macro.include.glsl.frag",
        "spv.debuginfo.multiline.glsl.frag",
        "spv.debuginfo.implicit_br.glsl.frag",
        "spv.debuginfo.non_ascii.glsl.frag",
        "spv.debuginfo.continued.glsl.vert",
        "spv.debuginfo.interface_bool.glsl.comp",
        "spv.debuginfo.sampler_type.glsl.frag",
        "spv.debuginfo.const_variables.glsl.frag",
        "spv.debuginfo.ubo.glsl.frag",
        "spv.debuginfo.declaration.glsl.frag",
    })),
    FileNameAsCustomTestSuffix
);

INSTANTIATE_TEST_SUITE_P(
    Glsl, GlslNonSemanticShaderDebugInfoVulkanLatestTest,
    ::testing::ValuesIn(std::vector<std::string>({
        "spv.debuginfo.descriptor_heap.glsl.comp",
        "spv.debuginfo.descriptor_heap.unused_16bit.glsl.comp",
        "spv.debuginfo.descriptor_heap.unused_8bit.glsl.comp",
        "spv.debuginfo.descriptor_heap.unused_bool.glsl.comp",
        "spv.debuginfo.descriptor_heap.unused_tensor.glsl.comp",
        "spv.debuginfo.descriptor_heap.source_types.glsl.comp",
        "spv.debuginfo.descriptor_heap.bool.glsl.comp",
        "spv.debuginfo.structured_descriptor_heap.glsl.comp",
        "spv.debuginfo.structured_descriptor_heap_khr.glsl.comp",
        "spv.debuginfo.rt_types.glsl.rgen",
        "spv.debuginfo.rt_nv_builtins.glsl.rahit",
        "spv.debuginfo.rt_ext_builtins.glsl.rahit",
        "spv.debuginfo.descriptorHeap.glsl.frag",
    })),
    FileNameAsCustomTestSuffix
);

INSTANTIATE_TEST_SUITE_P(
    Glsl, GlslSplitBarrierEXTTest,
    ::testing::ValuesIn(std::vector<std::string>({
        "spv.split.barrier.vert",
        "spv.split.barrier.comp"
    })),
    FileNameAsCustomTestSuffix
);
// clang-format on


}  // anonymous namespace
}  // namespace glslangtest
