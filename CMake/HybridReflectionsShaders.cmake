# FidelityFX SDK 1.1.4 sample and component permutations used with forward depth.
set(hybrid_shader_dir ${ENGINE_SOURCE_DIR}/Shaders/Renderer/FidelityFX)
set(hybrid_shader_output ${CMAKE_CURRENT_BINARY_DIR}/$<CONFIG>/CompiledShaders/HybridReflections)
file(GLOB_RECURSE hybrid_shader_inputs CONFIGURE_DEPENDS ${hybrid_shader_dir}/*.h ${hybrid_shader_dir}/*.hlsl ${hybrid_shader_dir}/*.hlsli)

function(add_hybrid_shader name source profile entry)
    set(output ${hybrid_shader_output}/${name}.dxil)
    set(dxc ${ENGINE_THIRD_PARTY_SOURCE_DIR}/DirectXShaderCompiler/bin/x64/dxc.exe)
    set(header ${hybrid_shader_output}/${name}.h)
    add_custom_command(OUTPUT ${output} ${header}
        COMMAND ${CMAKE_COMMAND} -E make_directory ${hybrid_shader_output}
        COMMAND ${dxc} -HV 2018 -T ${profile} -E ${entry} ${ARGN}
            -I ${hybrid_shader_dir}/Cauldron -I ${hybrid_shader_dir}/gpu
            -Fo ${output} -Fh ${header} -Vn Hsr_${name} ${hybrid_shader_dir}/${source}
        DEPENDS ${dxc} ${hybrid_shader_inputs} ${hybrid_shader_dir}/../Common/GBufferEncoding.hlsli
            ${hybrid_shader_dir}/../Lighting/LightingFrameData.hlsli ${hybrid_shader_dir}/../Lighting/GpuLightData.h
            ${hybrid_shader_dir}/../RayTracing/RTGeometry.slang ${hybrid_shader_dir}/../Common/SceneData.slang ${hybrid_shader_dir}/../Common/Material.slang
        VERBATIM)
    set(hybrid_shader_outputs ${hybrid_shader_outputs} ${output} ${header} PARENT_SCOPE)
endfunction()

set(sample_flags -D_HLSL=1 -DFAR_DEPTH=1.0 -DNEAR_DEPTH=0.0)
foreach(pass prepare_indirect_args_hw prepare_indirect_args_hybrid prepare_blue_noise copy_depth_and_reset_buffers primary_ray_tracing)
    add_hybrid_shader(${pass} HybridReflections/${pass}.hlsl cs_6_6 main ${sample_flags})
endforeach()
add_hybrid_shader(intersect_sw HybridReflections/Intersect.hlsl cs_6_6 main ${sample_flags} -DUSE_SSR=1 -DHSR_DEBUG=1)
add_hybrid_shader(intersect_hw HybridReflections/Intersect.hlsl cs_6_6 main ${sample_flags}
    -DUSE_INLINE_RAYTRACING=1 -DUSE_DEFERRED_RAYTRACING=1 -DHSR_DEBUG=1)
add_hybrid_shader(deferred_shade HybridReflections/Intersect.hlsl cs_6_6 DeferredShade ${sample_flags})
add_hybrid_shader(apply_reflections HybridReflections/apply_reflections.hlsl ps_6_6 ps_main ${sample_flags} -DHSR_DEBUG=1)
add_hybrid_shader(fullscreen Cauldron/fullscreen.hlsl vs_6_0 FullscreenVS ${sample_flags})

set(component_flags -DFFX_GPU=1 -DFFX_HLSL=1 -DFFX_HALF=0)
add_hybrid_shader(classifier DX12/classifier/ffx_classifier_reflections_pass.hlsl cs_6_6 CS ${component_flags})
foreach(pass reproject prefilter resolve_temporal)
    add_hybrid_shader(${pass} DX12/denoiser/ffx_denoiser_${pass}_reflections_pass.hlsl cs_6_6 CS ${component_flags})
endforeach()
add_hybrid_shader(spd DX12/spd/ffx_spd_downsample_pass.hlsl cs_6_6 CS ${component_flags} -DFFX_SPD_OPTION_DOWNSAMPLE_FILTER=1)

add_custom_target(HybridReflectionsShaders DEPENDS ${hybrid_shader_outputs})
add_dependencies(${ENGINE_RUNTIME} HybridReflectionsShaders)
target_include_directories(${ENGINE_RUNTIME} PRIVATE ${hybrid_shader_output})
set_target_properties(HybridReflectionsShaders PROPERTIES FOLDER "Horizon")
