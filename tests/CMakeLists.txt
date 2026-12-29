cmake_minimum_required(VERSION 3.16)
project(bridge_host_tests C)

enable_testing()

find_package(Python3 COMPONENTS Interpreter REQUIRED)

option(BRIDGE_HOST_SANITIZERS
       "Build host tests with AddressSanitizer/UndefinedBehaviorSanitizer" OFF)
if(BRIDGE_HOST_SANITIZERS)
    if(MSVC)
        add_compile_options(/fsanitize=address)
    elseif(CMAKE_C_COMPILER_ID MATCHES "GNU|Clang")
        add_compile_options(-fsanitize=address,undefined -fno-omit-frame-pointer)
        add_link_options(-fsanitize=address,undefined)
    else()
        message(FATAL_ERROR
                "BRIDGE_HOST_SANITIZERS requires MSVC (ASan) or GCC/Clang (ASan+UBSan)")
    endif()
endif()

set(stream_manager_dir "../firmware/components/stream_manager")
add_executable(test_stream_manager
               test_stream_manager.c
               "${stream_manager_dir}/stream_manager.c")
target_include_directories(test_stream_manager PRIVATE "${stream_manager_dir}/include")
set_target_properties(test_stream_manager PROPERTIES
                      C_STANDARD 11 C_STANDARD_REQUIRED YES C_EXTENSIONS NO)
if(MSVC)
    target_compile_options(test_stream_manager PRIVATE /W4 /WX)
elseif(CMAKE_C_COMPILER_ID MATCHES "GNU|Clang")
    target_compile_options(test_stream_manager PRIVATE -Wall -Wextra -Wpedantic -Werror)
endif()

add_test(NAME stream_manager COMMAND test_stream_manager)

set(awdl_dir "../firmware/components/awdl_research")
add_executable(test_awdl_action test_awdl_action.c "${awdl_dir}/awdl_action.c")
target_include_directories(test_awdl_action PRIVATE "${awdl_dir}/include")
set_target_properties(test_awdl_action PROPERTIES
                      C_STANDARD 11 C_STANDARD_REQUIRED YES C_EXTENSIONS NO)
if(MSVC)
    target_compile_options(test_awdl_action PRIVATE /W4 /WX)
    target_compile_definitions(test_awdl_action PRIVATE _CRT_SECURE_NO_WARNINGS)
elseif(CMAKE_C_COMPILER_ID MATCHES "GNU|Clang")
    target_compile_options(test_awdl_action PRIVATE -Wall -Wextra -Wpedantic -Werror)
endif()
add_test(NAME awdl_action COMMAND test_awdl_action)

add_executable(test_awdl_frame test_awdl_frame.c
               "${awdl_dir}/awdl_frame.c" "${awdl_dir}/awdl_action.c")
target_include_directories(test_awdl_frame PRIVATE "${awdl_dir}/include")
set_target_properties(test_awdl_frame PROPERTIES
                      C_STANDARD 11 C_STANDARD_REQUIRED YES C_EXTENSIONS NO)
if(MSVC)
    target_compile_options(test_awdl_frame PRIVATE /W4 /WX)
elseif(CMAKE_C_COMPILER_ID MATCHES "GNU|Clang")
    target_compile_options(test_awdl_frame PRIVATE -Wall -Wextra -Wpedantic -Werror)
endif()
add_test(NAME awdl_frame COMMAND test_awdl_frame)

add_executable(test_awdl_data test_awdl_data.c "${awdl_dir}/awdl_data.c")
target_include_directories(test_awdl_data PRIVATE "${awdl_dir}/include")
set_target_properties(test_awdl_data PROPERTIES
                      C_STANDARD 11 C_STANDARD_REQUIRED YES C_EXTENSIONS NO)
if(MSVC)
    target_compile_options(test_awdl_data PRIVATE /W4 /WX)
elseif(CMAKE_C_COMPILER_ID MATCHES "GNU|Clang")
    target_compile_options(test_awdl_data PRIVATE -Wall -Wextra -Wpedantic -Werror)
endif()
add_test(NAME awdl_data COMMAND test_awdl_data)

add_executable(test_awdl_link test_awdl_link.c "${awdl_dir}/awdl_link.c")
target_include_directories(test_awdl_link PRIVATE "${awdl_dir}/include")
set_target_properties(test_awdl_link PROPERTIES
                      C_STANDARD 11 C_STANDARD_REQUIRED YES C_EXTENSIONS NO)
if(MSVC)
    target_compile_options(test_awdl_link PRIVATE /W4 /WX)
elseif(CMAKE_C_COMPILER_ID MATCHES "GNU|Clang")
    target_compile_options(test_awdl_link PRIVATE -Wall -Wextra -Wpedantic -Werror)
endif()
add_test(NAME awdl_link COMMAND test_awdl_link)

add_executable(test_awdl_tcp_meta test_awdl_tcp_meta.c
               "${awdl_dir}/awdl_tcp_meta.c")
target_include_directories(test_awdl_tcp_meta PRIVATE "${awdl_dir}/include")
set_target_properties(test_awdl_tcp_meta PROPERTIES
                      C_STANDARD 11 C_STANDARD_REQUIRED YES C_EXTENSIONS NO)
if(MSVC)
    target_compile_options(test_awdl_tcp_meta PRIVATE /W4 /WX)
elseif(CMAKE_C_COMPILER_ID MATCHES "GNU|Clang")
    target_compile_options(test_awdl_tcp_meta PRIVATE -Wall -Wextra -Wpedantic -Werror)
endif()
add_test(NAME awdl_tcp_meta COMMAND test_awdl_tcp_meta)

add_executable(test_airdrop_advert test_airdrop_advert.c
               "${awdl_dir}/airdrop_advert.c")
target_include_directories(test_airdrop_advert PRIVATE "${awdl_dir}/include")
set_target_properties(test_airdrop_advert PROPERTIES
                      C_STANDARD 11 C_STANDARD_REQUIRED YES C_EXTENSIONS NO)
if(MSVC)
    target_compile_options(test_airdrop_advert PRIVATE /W4 /WX)
elseif(CMAKE_C_COMPILER_ID MATCHES "GNU|Clang")
    target_compile_options(test_airdrop_advert PRIVATE -Wall -Wextra -Wpedantic -Werror)
endif()
add_test(NAME airdrop_advert COMMAND test_airdrop_advert)

set(airdrop_protocol_dir "../firmware/components/airdrop_protocol")
add_executable(test_airdrop_http test_airdrop_http.c
               "${airdrop_protocol_dir}/airdrop_http.c")
target_include_directories(test_airdrop_http PRIVATE
                           "${airdrop_protocol_dir}/include")
set_target_properties(test_airdrop_http PROPERTIES
                      C_STANDARD 11 C_STANDARD_REQUIRED YES C_EXTENSIONS NO)
if(MSVC)
    target_compile_options(test_airdrop_http PRIVATE /W4 /WX)
    target_compile_definitions(test_airdrop_http PRIVATE _CRT_SECURE_NO_WARNINGS)
elseif(CMAKE_C_COMPILER_ID MATCHES "GNU|Clang")
    target_compile_options(test_airdrop_http PRIVATE -Wall -Wextra -Wpedantic -Werror)
endif()
add_test(NAME airdrop_http COMMAND test_airdrop_http)

add_executable(test_airdrop_chunk_stream
               test_airdrop_chunk_stream.c
               "${airdrop_protocol_dir}/airdrop_chunk_stream.c")
target_include_directories(test_airdrop_chunk_stream PRIVATE
                           "${airdrop_protocol_dir}/include")
set_target_properties(test_airdrop_chunk_stream PROPERTIES
                      C_STANDARD 11 C_STANDARD_REQUIRED YES C_EXTENSIONS NO)
if(MSVC)
    target_compile_options(test_airdrop_chunk_stream PRIVATE /W4 /WX)
    target_compile_definitions(test_airdrop_chunk_stream PRIVATE _CRT_SECURE_NO_WARNINGS)
elseif(CMAKE_C_COMPILER_ID MATCHES "GNU|Clang")
    target_compile_options(test_airdrop_chunk_stream PRIVATE -Wall -Wextra -Wpedantic -Werror)
endif()
add_test(NAME airdrop_chunk_stream COMMAND test_airdrop_chunk_stream)

add_executable(test_airdrop_upload test_airdrop_upload.c
               "${airdrop_protocol_dir}/airdrop_upload.c"
               third_party/puff.c)
target_include_directories(test_airdrop_upload PRIVATE
                           "${airdrop_protocol_dir}/include" third_party
                           "${CMAKE_CURRENT_SOURCE_DIR}")
set_target_properties(test_airdrop_upload PROPERTIES
                      C_STANDARD 11 C_STANDARD_REQUIRED YES C_EXTENSIONS NO)
if(MSVC)
    target_compile_options(test_airdrop_upload PRIVATE /W4 /WX)
    target_compile_definitions(test_airdrop_upload PRIVATE _CRT_SECURE_NO_WARNINGS)
    set_source_files_properties(third_party/puff.c PROPERTIES COMPILE_OPTIONS "/w")
elseif(CMAKE_C_COMPILER_ID MATCHES "GNU|Clang")
    target_compile_options(test_airdrop_upload PRIVATE -Wall -Wextra -Wpedantic -Werror)
    set_source_files_properties(third_party/puff.c PROPERTIES COMPILE_OPTIONS "-w")
endif()
add_test(NAME airdrop_upload COMMAND test_airdrop_upload)

add_executable(test_airdrop_dvzip test_airdrop_dvzip.c
               "${airdrop_protocol_dir}/airdrop_upload.c"
               "${airdrop_protocol_dir}/airdrop_dvzip_stream.c"
               third_party/puff.c)
target_include_directories(test_airdrop_dvzip PRIVATE
                           "${airdrop_protocol_dir}/include" third_party
                           "${CMAKE_CURRENT_SOURCE_DIR}")
set_target_properties(test_airdrop_dvzip PROPERTIES
                      C_STANDARD 11 C_STANDARD_REQUIRED YES C_EXTENSIONS NO)
if(MSVC)
    target_compile_options(test_airdrop_dvzip PRIVATE /W4 /WX)
    target_compile_definitions(test_airdrop_dvzip PRIVATE _CRT_SECURE_NO_WARNINGS)
    set_source_files_properties(third_party/puff.c PROPERTIES COMPILE_OPTIONS "/w")
elseif(CMAKE_C_COMPILER_ID MATCHES "GNU|Clang")
    target_compile_options(test_airdrop_dvzip PRIVATE -Wall -Wextra -Wpedantic -Werror)
    set_source_files_properties(third_party/puff.c PROPERTIES COMPILE_OPTIONS "-w")
endif()
add_test(NAME airdrop_dvzip COMMAND test_airdrop_dvzip)

add_executable(test_fuzz_smoke test_fuzz_smoke.c
               "${airdrop_protocol_dir}/airdrop_http.c"
               "${airdrop_protocol_dir}/airdrop_chunk_stream.c"
               "${airdrop_protocol_dir}/airdrop_upload.c"
               "${airdrop_protocol_dir}/airdrop_dvzip_stream.c"
               "${airdrop_protocol_dir}/airdrop_sender.c"
               "${airdrop_protocol_dir}/airdrop_bplist.c"
               third_party/puff.c)
target_include_directories(test_fuzz_smoke PRIVATE
                           "${airdrop_protocol_dir}/include" third_party
                           "${CMAKE_CURRENT_SOURCE_DIR}")
set_target_properties(test_fuzz_smoke PROPERTIES
                      C_STANDARD 11 C_STANDARD_REQUIRED YES C_EXTENSIONS NO)
if(MSVC)
    target_compile_options(test_fuzz_smoke PRIVATE /W4 /WX)
    target_compile_definitions(test_fuzz_smoke PRIVATE _CRT_SECURE_NO_WARNINGS)
    set_source_files_properties(third_party/puff.c PROPERTIES COMPILE_OPTIONS "/w")
elseif(CMAKE_C_COMPILER_ID MATCHES "GNU|Clang")
    target_compile_options(test_fuzz_smoke PRIVATE -Wall -Wextra -Wpedantic -Werror)
    set_source_files_properties(third_party/puff.c PROPERTIES COMPILE_OPTIONS "-w")
endif()
add_test(NAME fuzz_smoke COMMAND test_fuzz_smoke)

add_executable(test_airdrop_sender test_airdrop_sender.c
               "${airdrop_protocol_dir}/airdrop_sender.c"
               "${airdrop_protocol_dir}/airdrop_bplist.c"
               "${airdrop_protocol_dir}/airdrop_upload.c")
target_include_directories(test_airdrop_sender PRIVATE
                           "${airdrop_protocol_dir}/include")
set_target_properties(test_airdrop_sender PROPERTIES
                      C_STANDARD 11 C_STANDARD_REQUIRED YES C_EXTENSIONS NO)
if(MSVC)
    target_compile_options(test_airdrop_sender PRIVATE /W4 /WX)
    target_compile_definitions(test_airdrop_sender PRIVATE _CRT_SECURE_NO_WARNINGS)
elseif(CMAKE_C_COMPILER_ID MATCHES "GNU|Clang")
    target_compile_options(test_airdrop_sender PRIVATE -Wall -Wextra -Wpedantic -Werror)
endif()
add_test(NAME airdrop_sender COMMAND test_airdrop_sender
         WORKING_DIRECTORY "${CMAKE_CURRENT_BINARY_DIR}")
add_test(NAME sender_ask_plist
         COMMAND "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/test_sender_plist.py"
                 "${CMAKE_CURRENT_BINARY_DIR}/sender_ask_body.bin")
set_tests_properties(sender_ask_plist PROPERTIES DEPENDS airdrop_sender)
add_test(NAME sender_ask_plist_utf8
         COMMAND "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/test_sender_plist_utf8.py"
                 "${CMAKE_CURRENT_BINARY_DIR}/sender_ask_body_utf8.bin")
set_tests_properties(sender_ask_plist_utf8 PROPERTIES DEPENDS airdrop_sender)
add_test(NAME sender_ask_plist_matrix
         COMMAND "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/test_sender_plist_matrix.py"
                 "${CMAKE_CURRENT_BINARY_DIR}")
set_tests_properties(sender_ask_plist_matrix PROPERTIES DEPENDS airdrop_sender)

add_executable(test_airdrop_sender_session test_airdrop_sender_session.c
               "${airdrop_protocol_dir}/airdrop_sender_session.c"
               "${airdrop_protocol_dir}/airdrop_sender.c"
               "${airdrop_protocol_dir}/airdrop_bplist.c"
               "${airdrop_protocol_dir}/airdrop_http.c")
target_include_directories(test_airdrop_sender_session PRIVATE
                           "${airdrop_protocol_dir}/include"
                           "${CMAKE_CURRENT_SOURCE_DIR}")
set_target_properties(test_airdrop_sender_session PROPERTIES
                      C_STANDARD 11 C_STANDARD_REQUIRED YES C_EXTENSIONS NO)
if(MSVC)
    target_compile_options(test_airdrop_sender_session PRIVATE /W4 /WX)
    target_compile_definitions(test_airdrop_sender_session PRIVATE _CRT_SECURE_NO_WARNINGS)
elseif(CMAKE_C_COMPILER_ID MATCHES "GNU|Clang")
    target_compile_options(test_airdrop_sender_session PRIVATE -Wall -Wextra -Wpedantic -Werror)
endif()
add_test(NAME airdrop_sender_session COMMAND test_airdrop_sender_session)

add_executable(test_airdrop_sender_stream test_airdrop_sender_stream.c
               "${airdrop_protocol_dir}/airdrop_sender_session.c"
               "${airdrop_protocol_dir}/airdrop_sender.c"
               "${airdrop_protocol_dir}/airdrop_bplist.c"
               "${airdrop_protocol_dir}/airdrop_http.c")
target_include_directories(test_airdrop_sender_stream PRIVATE
                           "${airdrop_protocol_dir}/include"
                           "${CMAKE_CURRENT_SOURCE_DIR}")
set_target_properties(test_airdrop_sender_stream PROPERTIES
                      C_STANDARD 11 C_STANDARD_REQUIRED YES C_EXTENSIONS NO)
if(MSVC)
    target_compile_options(test_airdrop_sender_stream PRIVATE /W4 /WX)
    target_compile_definitions(test_airdrop_sender_stream PRIVATE _CRT_SECURE_NO_WARNINGS)
elseif(CMAKE_C_COMPILER_ID MATCHES "GNU|Clang")
    target_compile_options(test_airdrop_sender_stream PRIVATE -Wall -Wextra -Wpedantic -Werror)
endif()
add_test(NAME airdrop_sender_stream COMMAND test_airdrop_sender_stream)

add_executable(test_airdrop_sender_peer test_airdrop_sender_peer.c
               "${airdrop_protocol_dir}/airdrop_sender_peer.c"
               "${awdl_dir}/airdrop_advert.c")
target_include_directories(test_airdrop_sender_peer PRIVATE
                           "${airdrop_protocol_dir}/include" "${awdl_dir}/include")
set_target_properties(test_airdrop_sender_peer PROPERTIES
                      C_STANDARD 11 C_STANDARD_REQUIRED YES C_EXTENSIONS NO)
if(MSVC)
    target_compile_options(test_airdrop_sender_peer PRIVATE /W4 /WX)
    target_compile_definitions(test_airdrop_sender_peer PRIVATE _CRT_SECURE_NO_WARNINGS)
elseif(CMAKE_C_COMPILER_ID MATCHES "GNU|Clang")
    target_compile_options(test_airdrop_sender_peer PRIVATE -Wall -Wextra -Wpedantic -Werror)
endif()
add_test(NAME airdrop_sender_peer COMMAND test_airdrop_sender_peer)

add_executable(test_awdl_tls_trace test_awdl_tls_trace.c
               "${awdl_dir}/awdl_tls_trace.c")
target_include_directories(test_awdl_tls_trace PRIVATE "${awdl_dir}/include")
set_target_properties(test_awdl_tls_trace PROPERTIES
                      C_STANDARD 11 C_STANDARD_REQUIRED YES C_EXTENSIONS NO)
if(MSVC)
    target_compile_options(test_awdl_tls_trace PRIVATE /W4 /WX)
    target_compile_definitions(test_awdl_tls_trace PRIVATE _CRT_SECURE_NO_WARNINGS)
elseif(CMAKE_C_COMPILER_ID MATCHES "GNU|Clang")
    target_compile_options(test_awdl_tls_trace PRIVATE -Wall -Wextra -Wpedantic -Werror)
endif()
add_test(NAME awdl_tls_trace COMMAND test_awdl_tls_trace)

add_test(NAME ask_response_plist
         COMMAND "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/test_ask_response.py")

add_test(NAME discover_response_plist
         COMMAND "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/test_discover_response.py")

add_executable(test_r6_tls_scheduler
               test_r6_tls_scheduler.c
               "${airdrop_protocol_dir}/r6_tls_scheduler.c")
target_include_directories(test_r6_tls_scheduler PRIVATE
                           "${airdrop_protocol_dir}/include")
set_target_properties(test_r6_tls_scheduler PROPERTIES
                      C_STANDARD 11 C_STANDARD_REQUIRED YES C_EXTENSIONS NO)
if(MSVC)
    target_compile_options(test_r6_tls_scheduler PRIVATE /W4 /WX)
    target_compile_definitions(test_r6_tls_scheduler PRIVATE _CRT_SECURE_NO_WARNINGS)
elseif(CMAKE_C_COMPILER_ID MATCHES "GNU|Clang")
    target_compile_options(test_r6_tls_scheduler PRIVATE -Wall -Wextra -Wpedantic -Werror)
endif()
add_test(NAME r6_tls_scheduler COMMAND test_r6_tls_scheduler)

add_executable(test_airdrop_cpio_stream
               test_airdrop_cpio_stream.c
               "../firmware/components/airdrop_protocol/airdrop_upload.c")
target_include_directories(test_airdrop_cpio_stream PRIVATE
                           "../firmware/components/airdrop_protocol/include")
set_target_properties(test_airdrop_cpio_stream PROPERTIES
                      C_STANDARD 11 C_STANDARD_REQUIRED YES C_EXTENSIONS NO)
if(MSVC)
    target_compile_options(test_airdrop_cpio_stream PRIVATE /W4 /WX)
    target_compile_definitions(test_airdrop_cpio_stream PRIVATE _CRT_SECURE_NO_WARNINGS)
elseif(CMAKE_C_COMPILER_ID MATCHES "GNU|Clang")
    target_compile_options(test_airdrop_cpio_stream PRIVATE -Wall -Wextra -Wpedantic -Werror)
endif()
add_test(NAME airdrop_cpio_stream COMMAND test_airdrop_cpio_stream)

add_executable(test_airdrop_cpio test_airdrop_cpio.c
               "${airdrop_protocol_dir}/airdrop_upload.c")
target_include_directories(test_airdrop_cpio PRIVATE
                           "${airdrop_protocol_dir}/include")
set_target_properties(test_airdrop_cpio PROPERTIES
                      C_STANDARD 11 C_STANDARD_REQUIRED YES C_EXTENSIONS NO)
if(MSVC)
    target_compile_options(test_airdrop_cpio PRIVATE /W4 /WX)
    target_compile_definitions(test_airdrop_cpio PRIVATE _CRT_SECURE_NO_WARNINGS)
elseif(CMAKE_C_COMPILER_ID MATCHES "GNU|Clang")
    target_compile_options(test_airdrop_cpio PRIVATE -Wall -Wextra -Wpedantic -Werror)
endif()
add_test(NAME airdrop_cpio COMMAND test_airdrop_cpio)

add_executable(test_airdrop_receiver_session test_airdrop_receiver_session.c
               "${airdrop_protocol_dir}/airdrop_receiver_session.c")
target_include_directories(test_airdrop_receiver_session PRIVATE
                           "${airdrop_protocol_dir}/include")
set_target_properties(test_airdrop_receiver_session PROPERTIES
                      C_STANDARD 11 C_STANDARD_REQUIRED YES C_EXTENSIONS NO)
if(MSVC)
    target_compile_options(test_airdrop_receiver_session PRIVATE /W4 /WX)
    target_compile_definitions(test_airdrop_receiver_session PRIVATE
                               _CRT_SECURE_NO_WARNINGS)
elseif(CMAKE_C_COMPILER_ID MATCHES "GNU|Clang")
    target_compile_options(test_airdrop_receiver_session PRIVATE -Wall -Wextra -Wpedantic -Werror)
endif()
add_test(NAME airdrop_receiver_session COMMAND test_airdrop_receiver_session)

add_executable(test_airdrop_forward_queue test_airdrop_forward_queue.c
               "${airdrop_protocol_dir}/airdrop_forward_queue.c")
target_include_directories(test_airdrop_forward_queue PRIVATE
                           "${airdrop_protocol_dir}/include")
set_target_properties(test_airdrop_forward_queue PROPERTIES
                      C_STANDARD 11 C_STANDARD_REQUIRED YES C_EXTENSIONS NO)
if(MSVC)
    target_compile_options(test_airdrop_forward_queue PRIVATE /W4 /WX)
    target_compile_definitions(test_airdrop_forward_queue PRIVATE
                               _CRT_SECURE_NO_WARNINGS)
elseif(CMAKE_C_COMPILER_ID MATCHES "GNU|Clang")
    target_compile_options(test_airdrop_forward_queue PRIVATE -Wall -Wextra -Wpedantic -Werror)
endif()
add_test(NAME airdrop_forward_queue COMMAND test_airdrop_forward_queue)

add_executable(test_airdrop_forward test_airdrop_forward.c freertos_stub.c
               "${airdrop_protocol_dir}/airdrop_forward.c"
               "${airdrop_protocol_dir}/airdrop_forward_queue.c"
               "${airdrop_protocol_dir}/airdrop_relay.c"
               "${airdrop_protocol_dir}/airdrop_dvzip_stream.c"
               "${airdrop_protocol_dir}/airdrop_upload.c")
target_include_directories(test_airdrop_forward PRIVATE
                           "${CMAKE_CURRENT_SOURCE_DIR}/stubs"
                           "${airdrop_protocol_dir}/include")
set_target_properties(test_airdrop_forward PROPERTIES
                      C_STANDARD 11 C_STANDARD_REQUIRED YES C_EXTENSIONS NO)
if(MSVC)
    target_compile_options(test_airdrop_forward PRIVATE /W4 /WX)
    target_compile_definitions(test_airdrop_forward PRIVATE _CRT_SECURE_NO_WARNINGS)
elseif(CMAKE_C_COMPILER_ID MATCHES "GNU|Clang")
    target_compile_options(test_airdrop_forward PRIVATE -Wall -Wextra -Wpedantic -Werror)
endif()
add_test(NAME airdrop_forward COMMAND test_airdrop_forward)

add_executable(test_airdrop_bplist test_airdrop_bplist.c
               "${airdrop_protocol_dir}/airdrop_bplist.c")
target_include_directories(test_airdrop_bplist PRIVATE
                           "${airdrop_protocol_dir}/include")
set_target_properties(test_airdrop_bplist PROPERTIES
                      C_STANDARD 11 C_STANDARD_REQUIRED YES C_EXTENSIONS NO)
if(MSVC)
    target_compile_options(test_airdrop_bplist PRIVATE /W4 /WX)
    target_compile_definitions(test_airdrop_bplist PRIVATE _CRT_SECURE_NO_WARNINGS)
elseif(CMAKE_C_COMPILER_ID MATCHES "GNU|Clang")
    target_compile_options(test_airdrop_bplist PRIVATE -Wall -Wextra -Wpedantic -Werror)
endif()
add_test(NAME airdrop_bplist COMMAND test_airdrop_bplist
         WORKING_DIRECTORY "${CMAKE_CURRENT_BINARY_DIR}")
add_test(NAME bplist_generic_sample
         COMMAND "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/test_bplist_matrix.py"
                 "${CMAKE_CURRENT_BINARY_DIR}")
set_tests_properties(bplist_generic_sample PROPERTIES DEPENDS airdrop_bplist)

add_executable(test_airdrop_uti test_airdrop_uti.c
               "${airdrop_protocol_dir}/airdrop_uti.c")
target_include_directories(test_airdrop_uti PRIVATE
                           "${airdrop_protocol_dir}/include")
set_target_properties(test_airdrop_uti PROPERTIES
                      C_STANDARD 11 C_STANDARD_REQUIRED YES C_EXTENSIONS NO)
if(MSVC)
    target_compile_options(test_airdrop_uti PRIVATE /W4 /WX)
    target_compile_definitions(test_airdrop_uti PRIVATE _CRT_SECURE_NO_WARNINGS)
elseif(CMAKE_C_COMPILER_ID MATCHES "GNU|Clang")
    target_compile_options(test_airdrop_uti PRIVATE -Wall -Wextra -Wpedantic -Werror)
endif()
add_test(NAME airdrop_uti COMMAND test_airdrop_uti)

add_executable(test_airdrop_download test_airdrop_download.c
               "${airdrop_protocol_dir}/airdrop_download.c")
target_include_directories(test_airdrop_download PRIVATE
                           "${airdrop_protocol_dir}/include")
set_target_properties(test_airdrop_download PROPERTIES
                      C_STANDARD 11 C_STANDARD_REQUIRED YES C_EXTENSIONS NO)
if(MSVC)
    target_compile_options(test_airdrop_download PRIVATE /W4 /WX)
    target_compile_definitions(test_airdrop_download PRIVATE _CRT_SECURE_NO_WARNINGS)
elseif(CMAKE_C_COMPILER_ID MATCHES "GNU|Clang")
    target_compile_options(test_airdrop_download PRIVATE -Wall -Wextra -Wpedantic -Werror)
endif()
add_test(NAME airdrop_download COMMAND test_airdrop_download)

add_executable(test_airdrop_relay
               test_airdrop_relay.c
               "${airdrop_protocol_dir}/airdrop_relay.c")
target_include_directories(test_airdrop_relay PRIVATE
                           "${airdrop_protocol_dir}/include")
set_target_properties(test_airdrop_relay PROPERTIES
                      C_STANDARD 11 C_STANDARD_REQUIRED YES C_EXTENSIONS NO)
if(MSVC)
    target_compile_options(test_airdrop_relay PRIVATE /W4 /WX)
    target_compile_definitions(test_airdrop_relay PRIVATE _CRT_SECURE_NO_WARNINGS)
elseif(CMAKE_C_COMPILER_ID MATCHES "GNU|Clang")
    target_compile_options(test_airdrop_relay PRIVATE -Wall -Wextra -Wpedantic -Werror)
endif()
add_test(NAME airdrop_relay COMMAND test_airdrop_relay)

add_executable(test_airdrop_stream_pipeline
               test_airdrop_stream_pipeline.c
               "${airdrop_protocol_dir}/airdrop_relay.c"
               "${airdrop_protocol_dir}/airdrop_chunk_stream.c"
               "${airdrop_protocol_dir}/airdrop_dvzip_stream.c"
               "${airdrop_protocol_dir}/airdrop_upload.c")
target_include_directories(test_airdrop_stream_pipeline PRIVATE
                           "${airdrop_protocol_dir}/include")
set_target_properties(test_airdrop_stream_pipeline PROPERTIES
                      C_STANDARD 11 C_STANDARD_REQUIRED YES C_EXTENSIONS NO)
if(MSVC)
    target_compile_options(test_airdrop_stream_pipeline PRIVATE /W4 /WX)
    target_compile_definitions(test_airdrop_stream_pipeline PRIVATE _CRT_SECURE_NO_WARNINGS)
elseif(CMAKE_C_COMPILER_ID MATCHES "GNU|Clang")
    target_compile_options(test_airdrop_stream_pipeline PRIVATE -Wall -Wextra -Wpedantic -Werror)
endif()
add_test(NAME airdrop_stream_pipeline COMMAND test_airdrop_stream_pipeline)

add_executable(test_airdrop_dvzip_stream_stub
               test_airdrop_dvzip_stream_stub.c
               "${airdrop_protocol_dir}/airdrop_upload.c")
target_include_directories(test_airdrop_dvzip_stream_stub PRIVATE
                           third_party/tinfl_stub
                           "${airdrop_protocol_dir}/include")
set_target_properties(test_airdrop_dvzip_stream_stub PROPERTIES
                      C_STANDARD 11 C_STANDARD_REQUIRED YES C_EXTENSIONS NO)
if(MSVC)
    target_compile_options(test_airdrop_dvzip_stream_stub PRIVATE /W4 /WX)
    target_compile_definitions(test_airdrop_dvzip_stream_stub PRIVATE _CRT_SECURE_NO_WARNINGS)
elseif(CMAKE_C_COMPILER_ID MATCHES "GNU|Clang")
    target_compile_options(test_airdrop_dvzip_stream_stub PRIVATE -Wall -Wextra -Wpedantic -Werror)
endif()
add_test(NAME airdrop_dvzip_stream_stub COMMAND test_airdrop_dvzip_stream_stub)
