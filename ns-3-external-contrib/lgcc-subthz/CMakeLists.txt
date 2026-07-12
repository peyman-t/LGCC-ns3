# SPDX-License-Identifier: GPL-2.0-only
# Copyright (c) 2026 Peyman Teymoori

build_lib(
  LIBNAME lgcc-subthz
  SOURCE_FILES
    model/sub-thz-channel.cc
    model/sub-thz-net-device.cc
    model/blockage-predictor.cc
    model/lgcc-sender.cc
    model/lgcc-receiver.cc
    model/lgcc-router.cc
    model/lgcc-red-queue.cc
    model/lgcc-proxy-queue-disc.cc
    model/comparison-senders.cc
    model/tcp-lgcc.cc
    model/tcp-lgcc-loop.cc
    model/lgcc-relay-app.cc
    helper/lgcc-subthz-helper.cc
  HEADER_FILES
    model/sub-thz-channel.h
    model/sub-thz-net-device.h
    model/blockage-predictor.h
    model/lgcc-sender.h
    model/lgcc-receiver.h
    model/lgcc-router.h
    model/lgcc-red-queue.h
    model/lgcc-proxy-queue-disc.h
    model/comparison-senders.h
    model/tcp-lgcc.h
    model/tcp-lgcc-loop.h
    model/lgcc-relay-app.h
    helper/lgcc-subthz-helper.h
  LIBRARIES_TO_LINK
    ${libcore}
    ${libnetwork}
    ${libinternet}
    ${libpoint-to-point}
    ${libtraffic-control}
    ${libapplications}
    ${libstats}
)
