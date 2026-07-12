# SPDX-License-Identifier: GPL-2.0-only
# Copyright (c) 2026 Peyman Teymoori

build_lib_example(
  NAME lgcc-single-hop
  SOURCE_FILES lgcc-single-hop.cc
  LIBRARIES_TO_LINK
    ${liblgcc-subthz}
    ${libcore}
    ${libnetwork}
    ${libinternet}
    ${libpoint-to-point}
    ${libtraffic-control}
)

build_lib_example(
  NAME lgcc-multi-hop
  SOURCE_FILES lgcc-multi-hop.cc
  LIBRARIES_TO_LINK
    ${liblgcc-subthz}
    ${libcore}
    ${libnetwork}
    ${libinternet}
    ${libpoint-to-point}
    ${libtraffic-control}
)

build_lib_example(
  NAME lgcc-experiment-runner
  SOURCE_FILES lgcc-experiment-runner.cc
  LIBRARIES_TO_LINK
    ${liblgcc-subthz}
    ${libcore}
    ${libnetwork}
    ${libinternet}
    ${libpoint-to-point}
    ${libtraffic-control}
    ${libstats}
)

build_lib_example(
  NAME lgcc-packet-level
  SOURCE_FILES lgcc-packet-level.cc
  LIBRARIES_TO_LINK
    ${liblgcc-subthz}
    ${libcore}
    ${libnetwork}
    ${libinternet}
    ${libpoint-to-point}
    ${libtraffic-control}
    ${libapplications}
    ${libflow-monitor}
)

build_lib_example(
  NAME lgcc-packet-s1
  SOURCE_FILES lgcc-packet-s1.cc
  LIBRARIES_TO_LINK
    ${liblgcc-subthz}
    ${libcore}
    ${libnetwork}
    ${libinternet}
    ${libpoint-to-point}
    ${libtraffic-control}
    ${libapplications}
)

build_lib_example(
  NAME gen-predictor-data
  SOURCE_FILES gen-predictor-data.cc
  LIBRARIES_TO_LINK
    ${liblgcc-subthz}
    ${libcore}
    ${libnetwork}
    ${libinternet}
)

set(lgcc_packet_example_libraries
    ${liblgcc-subthz}
    ${libcore}
    ${libnetwork}
    ${libinternet}
    ${libpoint-to-point}
    ${libtraffic-control}
    ${libapplications}
)

build_lib_example(
  NAME ton-lgcc-loop
  SOURCE_FILES predictive/ton-lgcc-loop.cc
  LIBRARIES_TO_LINK ${lgcc_packet_example_libraries}
)

build_lib_example(
  NAME ton-packet-eval
  SOURCE_FILES predictive/ton-packet-eval.cc
  LIBRARIES_TO_LINK ${lgcc_packet_example_libraries}
)

build_lib_example(
  NAME ton-lgcc-chain
  SOURCE_FILES chained/ton-lgcc-chain.cc
  LIBRARIES_TO_LINK ${lgcc_packet_example_libraries}
)

build_lib_example(
  NAME ton-lgcc-chain3
  SOURCE_FILES chained/ton-lgcc-chain3.cc
  LIBRARIES_TO_LINK ${lgcc_packet_example_libraries}
)

build_lib_example(
  NAME ton-split-chain
  SOURCE_FILES chained/ton-split-chain.cc
  LIBRARIES_TO_LINK ${lgcc_packet_example_libraries}
)

build_lib_example(
  NAME ton-chain-coexist
  SOURCE_FILES chained/ton-chain-coexist.cc
  LIBRARIES_TO_LINK ${lgcc_packet_example_libraries}
)
