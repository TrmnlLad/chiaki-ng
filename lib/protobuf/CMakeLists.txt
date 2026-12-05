
# takion.pb.c/h are generated from takion.proto and committed, so building needs no protoc.
# Regenerate after editing takion.proto with:
#   python3 third-party/nanopb/generator/nanopb_generator.py -I lib/protobuf -D lib/protobuf lib/protobuf/takion.proto
# (needs the grpcio-tools pip package)

set(CHIAKI_LIB_PROTO_SOURCE_FILES "${CMAKE_CURRENT_SOURCE_DIR}/takion.pb.c" PARENT_SCOPE)
set(CHIAKI_LIB_PROTO_HEADER_FILES "${CMAKE_CURRENT_SOURCE_DIR}/takion.pb.h" PARENT_SCOPE)
set(CHIAKI_LIB_PROTO_INCLUDE_DIR "${CMAKE_CURRENT_SOURCE_DIR}" PARENT_SCOPE)

add_custom_target(chiaki-pb)
