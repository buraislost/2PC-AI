add_library(ObjectDetection STATIC
        InferenceBackend.h
        OnnxBackend.h
        OnnxBackend.cpp
        OpenVINOBackend.h
        OpenVINOBackend.cpp
        TensorRTBackend.h
        TensorRTBackend.cpp
        TensorRTKernels.h
        TensorRTKernels.cu
        YoloProcessor.h
        YoloProcessor.cpp
        RawDetProcessor.h
        RawDetProcessor.cpp
        ObjectDetectionManager.h
        ObjectDetectionManager.cpp
        GpuClockManager.h
        GpuClockManager.cpp
        DetectionConfig.h
        Detection.h
        ModelLoader.h
        ModelCatalog.h
        ModelCatalog.cpp
)

# Enable CUDA kernels
target_compile_definitions(ObjectDetection PRIVATE CUDA_KERNELS_ENABLED=0)

# Set CUDA properties for optimal compilation
set_target_properties(ObjectDetection PROPERTIES
    CUDA_ARCHITECTURES "75;80;86;89"
    CUDA_SEPARABLE_COMPILATION ON
    CUDA_RESOLVE_DEVICE_SYMBOLS ON
)

target_link_libraries(ObjectDetection PUBLIC
        ${OpenCV_LIBS}
        spdlog::spdlog
        openvino::runtime
        openvino::frontend::onnx
        ${ONNX_LIBRARY}
        ${CUDNN_LIBRARIES}
        ${TENSORRT_LIBRARIES}
        CUDA::cudart
        CUDA::cuda_driver
)

target_include_directories(ObjectDetection PUBLIC
        ${CMAKE_SOURCE_DIR}/src/include
        ${CMAKE_SOURCE_DIR}/src/common
        ${OpenCV_INCLUDE_DIRS}
        ${ONNX_INCLUDE_DIR}
        ${HALF_INCLUDE_DIRS}
        ${CUDNN_INCLUDE_DIR}
        ${TENSORRT_INCLUDE_DIR}
)

# Precompiled headers (C++ files only, CUDA files excluded automatically)
target_precompile_headers(ObjectDetection PRIVATE pch.h)
