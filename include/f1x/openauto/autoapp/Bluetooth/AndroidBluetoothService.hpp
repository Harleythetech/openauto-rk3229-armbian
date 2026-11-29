/*
*  This file is part of openauto project.
*  Copyright (C) 2018 f1x.studio (Michal Szwaj)
*
*  openauto is free software: you can redistribute it and/or modify
*  it under the terms of the GNU General Public License as published by
*  the Free Software Foundation; either version 3 of the License, or
*  (at your option) any later version.

*  openauto is distributed in the hope that it will be useful,
*  but WITHOUT ANY WARRANTY; without even the implied warranty of
*  MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
*  GNU General Public License for more details.
*
*  You should have received a copy of the GNU General Public License
*  along with openauto. If not, see <http://www.gnu.org/licenses/>.
*/

#pragma once

#include <QBluetoothAddress>
#include <QBluetoothServiceInfo>

namespace f1x::openauto::autoapp::bluetooth {

// The SDP record that tells a paired phone this head unit speaks Android Auto
// wireless. The UUID is Google's "Android Auto" RFCOMM service; the phone's
// Android Auto app browses paired devices for it and connects when found.
class AndroidBluetoothService {
 public:
  AndroidBluetoothService();

  bool registerService(int16_t portNumber, const QBluetoothAddress& bluetoothAddress);
  bool unregisterService();

 private:
  QBluetoothServiceInfo serviceInfo_;
};

}  // namespace f1x::openauto::autoapp::bluetooth
