// Copyright 2026 The Palmium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#include "components/palmsend/types.h"

namespace palmsend {

Peer::Peer() = default;
Peer::Peer(const Peer&) = default;
Peer& Peer::operator=(const Peer&) = default;
Peer::~Peer() = default;

NearbyDevice::NearbyDevice() = default;
NearbyDevice::NearbyDevice(const NearbyDevice&) = default;
NearbyDevice& NearbyDevice::operator=(const NearbyDevice&) = default;
NearbyDevice::~NearbyDevice() = default;

OutgoingFile::OutgoingFile() = default;
OutgoingFile::OutgoingFile(const OutgoingFile&) = default;
OutgoingFile::OutgoingFile(OutgoingFile&&) = default;
OutgoingFile& OutgoingFile::operator=(const OutgoingFile&) = default;
OutgoingFile& OutgoingFile::operator=(OutgoingFile&&) = default;
OutgoingFile::~OutgoingFile() = default;

Transfer::Transfer() = default;
Transfer::Transfer(const Transfer&) = default;
Transfer& Transfer::operator=(const Transfer&) = default;
Transfer::~Transfer() = default;

}  // namespace palmsend
