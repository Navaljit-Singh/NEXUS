cmake_minimum_required(VERSION 3.25)
project(NEXUS VERSION 0.1.0 LANGUAGES CXX)
set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)
set(CMAKE_EXPORT_COMPILE_COMMANDS ON)

# Build type defaults
if(NOT CMAKE_BUILD_TYPE)
  set(CMAKE_BUILD_TYPE Release)
endif()

# Compiler flags (GCC/Clang)
add_compile_options(
  -Wall -Wextra -Wpedantic
  -Wno-unused-parameter
  -Wno-deprecated-declarations
  $<$<CONFIG:Release>:-O3>
  $<$<CONFIG:Release>:-march=native>
  $<$<CONFIG:Debug>:-O0>
  $<$<CONFIG:Debug>:-g3>
  $<$<CONFIG:Debug>:-fsanitize=address,undefined>
)
add_link_options($<$<CONFIG:Debug>:-fsanitize=address,undefined>)

# Third-party dependencies
find_package(Protobuf REQUIRED)
find_package(OpenSSL REQUIRED)
find_package(Boost REQUIRED)
find_package(Arrow QUIET)
find_package(Parquet QUIET)

if(Arrow_FOUND AND Parquet_FOUND)
    add_compile_definitions(NEXUS_HAS_PARQUET=1)
    set(PARQUET_LIBRARIES Parquet::parquet_shared Arrow::arrow_shared)
else()
    # Fallback: check for Apache Arrow / Parquet C++ SDK bundled with pyarrow in the Python venv
    file(GLOB _PYARROW_DIRS
        "${CMAKE_CURRENT_SOURCE_DIR}/python/nexus_research/venv/lib/python*/site-packages/pyarrow"
        "${CMAKE_CURRENT_SOURCE_DIR}/python/.venv/lib/python*/site-packages/pyarrow"
    )
    set(_PYARROW_FOUND FALSE)
    foreach(_dir IN LISTS _PYARROW_DIRS)
        if(EXISTS "${_dir}/include/arrow/api.h" AND EXISTS "${_dir}/include/parquet/arrow/writer.h")
            file(GLOB _ARROW_LIBS "${_dir}/libarrow.so*")
            file(GLOB _PARQUET_LIBS "${_dir}/libparquet.so*")
            if(_ARROW_LIBS AND _PARQUET_LIBS)
                list(GET _ARROW_LIBS 0 _ARROW_LIB)
                list(GET _PARQUET_LIBS 0 _PARQUET_LIB)

                add_library(nexus_arrow SHARED IMPORTED)
                set_target_properties(nexus_arrow PROPERTIES
                    IMPORTED_LOCATION "${_ARROW_LIB}"
                    INTERFACE_INCLUDE_DIRECTORIES "${_dir}/include"
                )

                add_library(nexus_parquet SHARED IMPORTED)
                set_target_properties(nexus_parquet PROPERTIES
                    IMPORTED_LOCATION "${_PARQUET_LIB}"
                    INTERFACE_INCLUDE_DIRECTORIES "${_dir}/include"
                    INTERFACE_LINK_LIBRARIES nexus_arrow
                )

                set(CMAKE_BUILD_RPATH "${_dir}")
                add_compile_definitions(NEXUS_HAS_PARQUET=1)
                set(PARQUET_LIBRARIES nexus_parquet nexus_arrow)
                set(_PYARROW_FOUND TRUE)
                message(STATUS "Using bundled pyarrow C++ libraries from ${_dir}")
                break()
            endif()
        endif()
    endforeach()

    if(NOT _PYARROW_FOUND)
        message(STATUS "Apache Arrow/Parquet not found: ParquetWriter building with fallback writer")
        set(PARQUET_LIBRARIES "")
    endif()
endif()

# Protobuf code generation
protobuf_generate_cpp(PROTO_SRCS PROTO_HDRS proto/MarketDataFeed.proto)

# Include directories
include_directories(
    include
    ${CMAKE_CURRENT_BINARY_DIR}
    ${PROTOBUF_INCLUDE_DIRS}
    ${OPENSSL_INCLUDE_DIR}
    ${Boost_INCLUDE_DIRS}
)

# Source files grouped by subsystem
set(NEXUS_CORE_SOURCES
    src/core/config.cpp
    src/core/http_client.cpp
    src/core/logger.cpp)

set(NEXUS_MARKET_DATA_SOURCES
    src/market_data/market_data_decoder.cpp
    src/market_data/websocket_client.cpp
    src/market_data/upstox_feed.cpp)

set(NEXUS_ORDER_BOOK_SOURCES
    src/order_book/order_book.cpp
    src/order_book/bar_aggregator.cpp)

set(NEXUS_RISK_SOURCES
    src/risk/risk_manager.cpp)

set(NEXUS_OMS_SOURCES
    src/oms/order_manager.cpp
    src/oms/position_manager.cpp
    src/oms/upstox_order_client.cpp)

set(NEXUS_STRATEGY_SOURCES
    src/strategy/strategy_base.cpp
    src/strategy/sample_strategy.cpp
    src/strategy/vwap_strategy.cpp)

set(NEXUS_STORAGE_SOURCES
    src/storage/parquet_writer.cpp)

# NEXUS static library
add_library(nexus_lib STATIC
    ${PROTO_SRCS}
    ${PROTO_HDRS}
    ${NEXUS_CORE_SOURCES}
    ${NEXUS_MARKET_DATA_SOURCES}
    ${NEXUS_ORDER_BOOK_SOURCES}
    ${NEXUS_RISK_SOURCES}
    ${NEXUS_OMS_SOURCES}
    ${NEXUS_STRATEGY_SOURCES}
    ${NEXUS_STORAGE_SOURCES})

target_include_directories(nexus_lib PUBLIC 
    include 
    ${CMAKE_CURRENT_BINARY_DIR}
    ${PROTOBUF_INCLUDE_DIRS}
    ${OPENSSL_INCLUDE_DIR}
    ${Boost_INCLUDE_DIRS}
)

target_link_libraries(nexus_lib PUBLIC
    pthread
    ${PROTOBUF_LIBRARIES}
    OpenSSL::SSL
    OpenSSL::Crypto
    Boost::boost
    ${PARQUET_LIBRARIES}
)

# Main engine executable
add_executable(nexus_engine apps/nexus_engine/main.cpp)
target_link_libraries(nexus_engine PRIVATE nexus_lib)

# Test executables (using CTest)
enable_testing()

set(TEST_TARGETS
    test_spsc_queue
    test_order_book
    test_risk_manager
    test_indicators
    test_protobuf_decoder
    test_parquet_writer
    test_config
    test_upstox_oms
    test_vwap_strategy
)

foreach(test_name ${TEST_TARGETS})
    add_executable(${test_name} tests/${test_name}.cpp)
    target_include_directories(${test_name} PRIVATE 
        include
        ${CMAKE_CURRENT_BINARY_DIR}
    )
    target_link_libraries(${test_name} PRIVATE nexus_lib)
    add_test(NAME ${test_name} COMMAND ${test_name})
endforeach()
