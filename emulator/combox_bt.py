"""The hardware on the Combox's Bluetooth line: the chip it was built with (a CSR on a serial line, HCI over UART), simulated with
Google's Bumble (Apache-2.0, https://github.com/google/bumble).  docs/research/COMBOX-EMULATION.md

The Combox's own software is on one side of the chip.  The other side is the air: a Bumble LocalLink, with a phone on it."""
import array
import asyncio
import logging
import json
import os
import shutil
import struct
import subprocess
import sys
import threading
import wave
from types import SimpleNamespace

from bumble import a2dp, avc, avdtp, avrcp, core, hci, hfp, lmp, rfcomm, sdp
from bumble.controller import Controller
from bumble.device import Device, DeviceConfiguration
from bumble.hci import HCI_ErrorCode as Err
from bumble.hci import LmpFeatureMask as F
from bumble.host import Host
from bumble.link import LocalLink
from bumble.transport.common import AsyncPipeSink

from cic import console

log = logging.getLogger('combox.bt')
BCCMD = 0xFC00                                                   # CSR's own command: 0xC2, then type, length, number, variable, status (16 bits each), data
WARM_RESET = 0x4002
# settings that are only kept and read back: command to read, to write, value after the start; True: one per connection (the handle comes first)
SETTINGS = [(0x0C15, 0x0C16, 'a01f', False),                     # connection accept timeout
            (0x0C17, 0x0C18, '0020', False),                     # page timeout
            (0x0C1B, 0x0C1C, '00081200', False),                 # page scan
            (0x0C1D, 0x0C1E, '00101200', False),                 # inquiry scan
            (0x0C1F, 0x0C20, '00', False),                       # authentication
            (0x0C21, 0x0C22, '00', False),                       # encryption
            (0x0C25, 0x0C26, '6000', False),                     # voice
            (0x0C27, 0x0C28, '0000', True),                      # flush timeout
            (0x0C36, 0x0C37, '007d', True),                      # link supervision timeout
            (0x0C39, 0x0C3A, '01338b9e', False),                 # access codes
            (0x0C42, 0x0C43, '00', False),                       # inquiry scan type
            (0x0C44, 0x0C45, '00', False),                       # inquiry mode: 1 = results with the signal strength
            (0x0C46, 0x0C47, '00', False),                       # page scan type
            (0x080C, 0x080D, '0000', True),                      # link policy
            (0x080E, 0x080F, '0000', False)]                     # link policy of new connections
READ, WRITE = {r: (w, v, c) for r, w, v, c in SETTINGS}, {w: (r, v, c) for r, w, v, c in SETTINGS}


class Pairing:
    """one authentication on the air, between two chips: with the key both have, else with a PIN"""
    def __init__(self, first, second, then=None):
        self.chips, self.pins, self.then = (first, second), {}, then
        first.pairings[second.public_address] = second.pairings[first.public_address] = self
        first.event(0x17, bytes(second.public_address))                              # Link Key Request

    def other(self, chip):
        return self.chips[chip is self.chips[0]]

    def end(self, status):
        first, second = self.chips
        for c in self.chips:
            c.pairings.pop(self.other(c).public_address, None)
        if self.then:
            self.then(status)
        elif handle := first.handle_of(second.public_address):
            first.event(0x06, struct.pack('<BH', status, handle))                    # Authentication Complete

    def key(self, chip, key):
        """`chip`'s host has this key (None: none)"""
        first, second = self.chips
        if chip is first:
            self.first_key = key
            if key:
                second.event(0x17, bytes(first.public_address))                      # Link Key Request
            else:
                for c in self.chips:
                    c.event(0x16, bytes(self.other(c).public_address))               # PIN Code Request
        else:
            self.end(Err.SUCCESS if key == self.first_key else Err.PIN_OR_KEY_MISSING_ERROR)

    def pin(self, chip, pin):
        self.pins[chip] = pin
        if pin is None:
            self.end(Err.PIN_OR_KEY_MISSING_ERROR)
        elif len(self.pins) == 2:
            if len(set(self.pins.values())) == 1:
                key = os.urandom(16)
                for c in self.chips:
                    c.event(0x18, bytes(self.other(c).public_address) + key + b'\0')   # Link Key Notification, combination key
                self.end(Err.SUCCESS)
            else:
                self.end(Err.AUTHENTICATION_FAILURE_ERROR)


class Chip(Controller):
    """a classic-only chip of 2007: Bluetooth 2.0, no secure simple pairing.  Bumble's Controller has the connections; here is what it lacks"""
    hci_version = lmp_version = hci.HCI_VERSION_BLUETOOTH_CORE_2_0_EDR
    manufacturer_company_identifier = 10                         # Cambridge Silicon Radio
    lmp_features = (F.LMP_3_SLOT_PACKETS | F.LMP_5_SLOT_PACKETS | F.ENCRYPTION | F.ROLE_SWITCH | F.SNIFF_MODE | F.SCO_LINK | F.HV2_PACKETS | F.HV3_PACKETS
                    | F.EXTENDED_SCO_LINK_EV3_PACKETS)
    lmp_features_max_page_number = 0
    acl_data_packet_length = 310
    total_num_acl_data_packets = 10

    def __init__(self, *args, **kw):
        super().__init__(*args, **kw)
        self.settings, self.pairings, self.device_class = {}, {}, 0

    # -- to the host --------------------------------------------------------------------------------------------------------------------------
    def send_hci_packet(self, packet):
        if isinstance(packet, hci.HCI_Connection_Request_Event) and (peer := self.peer(packet.bd_addr)):
            packet = hci.HCI_Connection_Request_Event(bd_addr=packet.bd_addr, class_of_device=peer.device_class, link_type=packet.link_type)
        if not isinstance(packet, hci.HCI_AclDataPacket):
            log.info('%s -> %s', self.name, ' '.join(str(packet).split()))
        super().send_hci_packet(packet)

    def event(self, code, parameters: bytes):
        self.send_hci_packet(hci.HCI_Event.from_bytes(bytes((hci.HCI_EVENT_PACKET, code, len(parameters))) + parameters))

    def complete(self, op, data=b''):
        """Command Complete, success"""
        log.info('%s -> %04x done %s', self.name, op, data.hex())
        p = struct.pack('<BHB', 1, op, 0) + data
        asyncio.get_running_loop().call_soon(self.host.on_packet, bytes((hci.HCI_EVENT_PACKET, 0x0E, len(p))) + p)

    def status(self, op, status=Err.SUCCESS):
        self._send_hci_command_status(status, op)

    # -- the air -----------------------------------------------------------------------------------------------------------------------------
    def peer(self, address):
        return self.link.find_classic_controller(address)

    def on_link_acl_data(self, sender_address, transport, data):
        """what came over the air, in pieces no longer than the longest packet of Bluetooth 2.0 (DH5); the Combox takes no longer ones"""
        handle = self.handle_of(sender_address)
        for i in range(0, len(data) if handle else 0, 339):
            part = data[i:i + 339]
            self.send_hci_packet(hci.HCI_AclDataPacket(handle, 1 if i else 2, 0, len(part), part))

    def handle_of(self, address):
        c = self.classic_connections.get(address)
        return c and c.handle

    # -- from the host -----------------------------------------------------------------------------------------------------------------------
    def on_hci_command(self, command):
        log.warning('%s: command %04x is not known here', self.name, command.op_code)
        self.status(command.op_code, Err.UNKNOWN_HCI_COMMAND_ERROR)

    def on_hci_command_packet(self, command):
        op, p = command.op_code, command.parameters
        log.info('%s <- %s', self.name, ' '.join(str(command).split()))
        if op == hci.HCI_RESET_COMMAND:
            self.settings, self.pairings = {}, {}
        elif op == hci.HCI_WRITE_CLASS_OF_DEVICE_COMMAND:
            self.device_class = int.from_bytes(p[:3], 'little')
        if op in WRITE:
            _, _, of_connection = WRITE[op]
            key = (op, p[:2]) if of_connection else op
            self.settings[key] = p[2:] if of_connection else p
            self.complete(op, p[:2] if of_connection else b'')
        elif op in READ:
            w, value, of_connection = READ[op]
            key = (w, p[:2]) if of_connection else w
            self.complete(op, (p[:2] if of_connection else b'') + self.settings.get(key, bytes.fromhex(value)))
        elif handler := getattr(self, 'do_%04x' % op, None):
            handler(op, p)
        else:
            super().on_hci_command_packet(command)

    def do_fc00(self, op, p):                                    # BCCMD
        kind, words, number, variable, _ = struct.unpack_from('<5H', p, 1)
        if variable == WARM_RESET:
            # the chip starts again: no answer, then a Command Status for no command, which libpal_bt waits for (0x1506)
            asyncio.get_running_loop().call_later(0.2, self.status, 0)
        else:                                                    # GETRESP, all done; what was asked for: as it came
            self.event(0xFF, b'\xc2' + struct.pack('<5H', 1, words, number, variable, 0) + p[11:])

    def do_0c35(self, op, p):                                    # Host Number Of Completed Packets: has no answer
        pass

    def do_0c05(self, op, p):                                    # event filter
        self.complete(op)

    def do_0c0d(self, op, p):                                    # keys kept in the chip: none
        self.complete(op, struct.pack('<HH', 0, 0))

    def do_0c11(self, op, p):
        self.complete(op, b'\0')

    def do_0c12(self, op, p):
        self.complete(op, struct.pack('<H', 0))

    def do_0c19(self, op, p):                                    # scan enable
        self.complete(op, bytes((self.classic_scan_enable,)))

    def do_0c2d(self, op, p):                                    # transmit power
        self.complete(op, p[:2] + b'\0')

    def do_0c38(self, op, p):                                    # number of access codes
        self.complete(op, b'\x02')

    def do_0809(self, op, p):                                    # role
        c = self.find_classic_connection_by_handle(*struct.unpack('<H', p[:2]))
        self.complete(op, p[:2] + bytes((c.role if c else 0,)))

    def do_1403(self, op, p):                                    # link quality
        self.complete(op, p[:2] + b'\xff')

    def do_1405(self, op, p):                                    # signal strength
        self.complete(op, p[:2] + b'\0')

    def do_0401(self, op, p):                                    # search devices
        self.status(op)
        self.search = asyncio.get_running_loop().create_task(self.searching())

    async def searching(self):
        await asyncio.sleep(1)
        for c in self.link.controllers:
            if c is not self and c.classic_scan_enable & 1:
                rssi = self.settings.get(0x0C45, b'\0')[0]
                self.event(0x22 if rssi else 0x02, b'\1' + bytes(c.public_address) + (b'\1\0' if rssi else b'\1\0\0') + c.device_class.to_bytes(3, 'little') + b'\0\0' + (b'\xd0' if rssi else b''))
        await asyncio.sleep(2)
        self.event(0x01, b'\0')

    def do_0402(self, op, p):                                    # end the search
        self.search.cancel()
        self.complete(op)

    def on_hci_create_connection_command(self, command):
        if (peer := self.peer(command.bd_addr)) and peer.classic_scan_enable & 2:
            return super().on_hci_create_connection_command(command)
        self.status(command.op_code)
        asyncio.get_running_loop().call_later(5, self.on_classic_connection_complete, command.bd_addr, Err.PAGE_TIMEOUT_ERROR)

    def on_hci_accept_connection_request_command(self, command):
        """with "authentication" set in one of the chips, the two pair before the connection is complete"""
        peer = self.peer(command.bd_addr)
        first = next((c for c in (self, peer) if c.settings.get(0x0C20) == b'\1'), None)
        if not first or peer.public_address not in self.classic_connections:
            return super().on_hci_accept_connection_request_command(command)

        def then(status):
            if status == Err.SUCCESS:
                self._send_hci_command_status = lambda *_: None  # said already
                Controller.on_hci_accept_connection_request_command(self, command)
                del self._send_hci_command_status
            else:
                self.refuse(peer.public_address, status)
        self.status(command.op_code)
        Pairing(first, self if first is peer else peer, then)

    def refuse(self, address, reason):
        self.classic_connections.pop(address, None)
        self.send_lmp_packet(address, lmp.LmpNotAccepted(lmp.Opcode.LMP_HOST_CONNECTION_REQ, reason))
        self.on_classic_connection_complete(address, reason)

    def do_040a(self, op, p):                                    # refuse a connection, or only the sound of a call: the Combox uses both commands for that
        self.status(op)
        address = hci.Address(p[:6], hci.Address.PUBLIC_DEVICE_ADDRESS)
        if address in self.sco_links and not self.sco_links[address].handle:
            link = self.sco_links.pop(address)
            self.send_lmp_packet(address, lmp.LmpNotAcceptedExt(lmp.Opcode.LMP_ESCO_LINK_REQ & 0xFF, p[6]))
            self.on_classic_sco_connection_complete(address, p[6], link.link_type)
        else:
            self.refuse(address, p[6])
    do_042a = do_040a

    def on_hci_remote_name_request_command(self, command):
        if self.peer(command.bd_addr):
            return super().on_hci_remote_name_request_command(command)
        self.status(command.op_code)
        asyncio.get_running_loop().call_later(5, self.event, 0x07, bytes((Err.PAGE_TIMEOUT_ERROR,)) + bytes(command.bd_addr) + bytes(248))

    def do_040f(self, op, p):                                    # packet types
        self.status(op)
        self.event(0x1D, b'\0' + p[:4])

    def do_041d(self, op, p):                                    # the other chip's version
        c = self.find_classic_connection_by_handle(*struct.unpack('<H', p[:2]))
        peer = self.peer(c.peer_address)
        self.status(op)
        self.event(0x0C, b'\0' + p[:2] + struct.pack('<BHH', peer.lmp_version, peer.manufacturer_company_identifier, peer.lmp_subversion))

    def do_041f(self, op, p):                                    # clock offset
        self.status(op)
        self.event(0x1C, b'\0' + p[:2] + b'\0\0')

    def do_0807(self, op, p):                                    # quality of service
        self.status(op)
        self.event(0x0D, b'\0' + p)

    # -- pairing ------------------------------------------------------------------------------------------------------------------------------
    def do_0411(self, op, p):                                    # Authentication Requested
        self.status(op)
        Pairing(self, self.peer(self.find_classic_connection_by_handle(*struct.unpack('<H', p[:2])).peer_address))

    def pairing(self, op, p):
        self.complete(op, p[:6])
        return self.pairings.get(hci.Address(p[:6], hci.Address.PUBLIC_DEVICE_ADDRESS))

    def do_040b(self, op, p):                                    # the key
        if a := self.pairing(op, p):
            a.key(self, p[6:22])

    def do_040c(self, op, p):                                    # no key
        if a := self.pairing(op, p):
            a.key(self, None)

    def do_040d(self, op, p):                                    # the PIN
        if a := self.pairing(op, p):
            a.pin(self, p[7:7 + p[6]])

    def do_040e(self, op, p):                                    # no PIN
        if a := self.pairing(op, p):
            a.pin(self, None)

    def do_0413(self, op, p):                                    # encryption
        c = self.find_classic_connection_by_handle(*struct.unpack('<H', p[:2]))
        peer = self.peer(c.peer_address)
        self.status(op)
        self.event(0x08, b'\0' + p[:3])
        peer.event(0x08, struct.pack('<BHB', 0, peer.handle_of(self.public_address), p[2]))

    # -- the sound of a call: only that the channel is there; the sound itself goes from the chip to the audio hardware, not over this line -----
    def do_0428(self, op, p):
        self.on_hci_enhanced_setup_synchronous_connection_command(SimpleNamespace(op_code=op, connection_handle=struct.unpack('<H', p[:2])[0]))

    def do_0429(self, op, p):
        self.on_hci_enhanced_accept_synchronous_connection_request_command(SimpleNamespace(op_code=op, bd_addr=hci.Address(p[:6], hci.Address.PUBLIC_DEVICE_ADDRESS)))



PASSKEY = '1234'
CONTACTS = [('Anna Example', '+493023125001'), ('Ben Example', '+493023125002'), ('Clara Example', '+493023125003')]   # numbers reserved for films


class HandsFree(hfp.AgProtocol):
    """Bumble's phone side of a hands-free connection, with what a car of 2009 asks for besides: maker and model, the phone book"""
    ANSWERS = {'ATE0': '', '+CGMI': 'Emulator', '+CGMM': 'Emulator phone', '+CGMR': '1', '+CGSN': '000000000000000', '+GMI': 'Emulator', '+GMM': 'Emulator phone', '+GMR': '1', '+CIMI': '001010000000001',
               '+CSCS=?': '+CSCS: ("UTF-8","GSM")', '+CSCS?': '+CSCS: "UTF-8"',
               '+CSCS="UTF-8"': '', '+COPS=3,0': '', '+COPS?': '+COPS: 0,0,"Emulator"', '+CREG?': '+CREG: 0,1', '+CREG=1': '', '+CSQ': '+CSQ: 25,99', '+CBC': '+CBC: 0,100',
               '+CPIN?': '+CPIN: READY', '+CNUM': '+CNUM: ,"+493023125000",145,,4', '+NREC=0': '', '+CPBS=?': '+CPBS: ("ME")', '+CPBS?': '+CPBS: "ME",%d,100' % len(CONTACTS),
               '+CPBS="ME"': '', '+CPBR=?': '+CPBR: (1-%d),40,30' % len(CONTACTS)}

    def _read_at(self, data: bytes):
        self.read_buffer.extend(data)
        while (end := self.read_buffer.find(b'\r')) >= 0:
            line, self.read_buffer = self.read_buffer[:end].decode(errors='replace').strip(), self.read_buffer[end + 1:]
            log.info('PHONE is asked %s', line)
            command = line.removeprefix('AT') if line.startswith('AT+') else line
            if command in self.ANSWERS:
                if self.ANSWERS[command]:
                    self.send_response(self.ANSWERS[command])
                self.send_ok()
            elif command.startswith('+CPBR='):
                first, _, last = command[6:].partition(',')
                for i, (name, number) in list(enumerate(CONTACTS, 1))[int(first) - 1:int(last or first)]:
                    self.send_response('+CPBR: %d,"%s",145,"%s"' % (i, number, name))
                self.send_ok()
            else:                                                # Bumble's own; it takes one line at a time and does not answer what it cannot read
                rest, self.read_buffer = self.read_buffer, bytearray()
                try:
                    super()._read_at(line.encode() + b'\r')
                except (hfp.HfpProtocolError, TypeError, ValueError):
                    self.send_error()
                self.read_buffer = rest


OWN_SONG = ('Emulator song', 'Emulator phone', os.path.join(os.path.dirname(os.path.abspath(__file__)), 'combox_song.sbc'))


def song(path: str = '') -> tuple[str, str, bytes]:
    """a song for the phone, title, artist and sound: any music file, for which it needs ffmpeg; '' = its own one"""
    if not path:
        with open(OWN_SONG[2], 'rb') as f:
            return OWN_SONG[0], OWN_SONG[1], f.read()
    if not os.path.isfile(path):
        raise ValueError('there is no file %s' % path)
    if not (shutil.which('ffmpeg') and shutil.which('ffprobe')):
        raise ValueError('a music file needs ffmpeg, which is not installed here')
    sound = subprocess.run(['ffmpeg', '-v', 'error', '-i', path, '-map', '0:a:0', '-ar', '44100', '-ac', '2', '-c:a', 'sbc', '-b:a', '320k', '-f', 'sbc', '-'], capture_output=True)
    if sound.returncode or not sound.stdout:
        raise ValueError('ffmpeg cannot read %s: %s' % (path, sound.stderr.decode(errors='replace').strip()[-200:]))
    about = subprocess.run(['ffprobe', '-v', 'error', '-show_entries', 'format_tags=title,artist', '-of', 'json', path], capture_output=True, text=True).stdout
    tags = {k.lower(): v for k, v in json.loads(about or '{}').get('format', {}).get('tags', {}).items()}
    return tags.get('title') or os.path.splitext(os.path.basename(path))[0], tags.get('artist', ''), sound.stdout


class Remote(avrcp.Protocol):
    """Bumble's target of a remote control, and what is playing: title, artist, how long (it has no answer to that)"""
    def __init__(self, music):
        super().__init__(music.delegate)
        self.music = music

    def _on_command_pdu(self, pdu_id, pdu):
        log.info('MUSIC is asked %s %s', getattr(pdu_id, 'name', pdu_id), pdu.hex())
        if pdu_id != avrcp.PduId.GET_ELEMENT_ATTRIBUTES:
            return super()._on_command_pdu(pdu_id, pdu)
        label, self.receive_command_state = self.receive_command_state.transaction_label, None
        wanted = avrcp.Command.from_bytes(pdu_id, pdu).attribute_ids
        self.send_avrcp_response(label, avc.ResponseFrame.ResponseCode.IMPLEMENTED_OR_STABLE, avrcp.GetElementAttributesResponse(
            [avrcp.MediaAttribute(a, avrcp.CharacterSetId.UTF_8, v) for a, v in self.music.tags().items() if not wanted or a in wanted]))


class Buttons(avrcp.Delegate):
    """the car's buttons for the music"""
    def __init__(self, music):
        super().__init__([avrcp.EventId.PLAYBACK_STATUS_CHANGED, avrcp.EventId.TRACK_CHANGED])
        self.music, self.current_track_uid = music, 1

    async def on_key_event(self, key, pressed, data):
        if pressed:
            await self.music.button(key)


class Music:
    """the phone's music: songs as files of SBC frames (44100 Hz, stereo), sent to the car as a stream, one after the other, over and over"""
    RATE, FRAME = 44100, 128                                     # samples in one SBC frame

    def __init__(self, phone, songs: list):
        self.phone, self.songs, self.at, self.source, self.pump, self.playing = phone, songs, 0, None, None, False   # songs: (title, artist, SBC data)
        self.sent = 0                                            # packets, for the tests
        self.delegate = Buttons(self)
        self.remote = Remote(self)

    @staticmethod
    def size(data):
        """bytes of a frame: 16 blocks, 8 subbands, two voices; [2]: the bitpool"""
        return 12 + 2 * data[2]

    def listen(self, device):
        """what the car finds and connects to"""
        self.remote.listen(device)
        avdtp.Listener.for_device(device).on('connection', self.opened)
        device.sdp_service_records[0x10002] = a2dp.make_audio_source_service_sdp_records(0x10002, (1, 2))
        device.sdp_service_records[0x10003] = avrcp.TargetServiceSdpRecord(0x10003, (1, 2), (1, 3), avrcp.TargetFeatures.CATEGORY_1).to_service_attributes()
        device.sdp_service_records[0x10004] = avrcp.ControllerServiceSdpRecord(0x10004, (1, 2), (1, 3), avrcp.ControllerFeatures.CATEGORY_1).to_service_attributes()

    def opened(self, protocol):
        S = a2dp.SbcMediaCodecInformation
        self.source = protocol.add_source(avdtp.MediaCodecCapabilities(avdtp.AVDTP_AUDIO_MEDIA_TYPE, a2dp.CodecType.SBC, S(
            S.SamplingFrequency.SF_44100, S.ChannelMode.STEREO, S.BlockLength.BL_16, S.Subbands.S_8, S.AllocationMethod.LOUDNESS, 2, 53)), self)

    async def connect(self):
        """once the calls are connected the phone offers its music by itself; the car waits 5 s for that before it closes its pairing page"""
        if self.source:
            return
        try:
            protocol = await avdtp.Protocol.connect(self.phone.connection)
            self.opened(protocol)
            await protocol.discover_remote_endpoints()
            stream = await protocol.create_stream(self.source, protocol.find_remote_sink_by_codec(avdtp.AVDTP_AUDIO_MEDIA_TYPE, a2dp.CodecType.SBC))
            await stream.open()
            await self.remote.connect(self.phone.connection)
            self.phone.note('music')
        except Exception as e:                                   # the car has Bluetooth music switched off
            self.source = None
            log.info('MUSIC not connected: %r', e)

    # -- the stream (Bumble's MediaPacketPump, with a clock in samples) -------------------------------------------------------------------------
    async def start(self, channel):
        await self.stop()
        self.phone.note('song: ' + self.songs[self.at][0])
        self.pump = asyncio.get_running_loop().create_task(self.stream(channel))

    async def stop(self):
        if self.pump:
            self.pump.cancel()
            self.pump = None

    async def stream(self, channel):
        begin, frames, number = asyncio.get_running_loop().time(), 0, 0
        while True:
            data = self.songs[self.at][2]
            size = self.size(data)
            many = min((channel.peer_mtu - 13) // size, 7)
            for i in range(0, len(data) - size + 1, many * size):
                part = data[i:i + many * size]
                n = len(part) // size
                await asyncio.sleep(begin + frames * self.FRAME / self.RATE - asyncio.get_running_loop().time())
                channel.write(struct.pack('>BBHII', 0x80, 96, number & 0xFFFF, frames * self.FRAME & 0xFFFFFFFF, 1) + bytes((n,)) + part)
                frames, number, self.sent = frames + n, number + 1, self.sent + 1
            self.skip(1)

    # -- what is playing -----------------------------------------------------------------------------------------------------------------------
    def tags(self):
        title, artist, data = self.songs[self.at]
        size, a = self.size(data), avrcp.MediaAttributeId
        return {a.TITLE: title, a.ARTIST_NAME: artist, a.ALBUM_NAME: 'Emulator phone', a.TRACK_NUMBER: str(self.at + 1), a.TOTAL_NUMBER_OF_TRACKS: str(len(self.songs)),
                a.PLAYING_TIME: str(len(data) // size * self.FRAME * 1000 // self.RATE)}

    def skip(self, by):
        self.at = (self.at + by) % len(self.songs)
        self.delegate.current_track_uid = self.at + 1
        self.phone.note('song: ' + self.songs[self.at][0])
        self.remote.notify_track_changed(self.at + 1)

    async def button(self, key):
        O = avc.PassThroughFrame.OperationId
        log.info('MUSIC button %s', key.name)
        if key in (O.PLAY, O.PAUSE, O.STOP):                     # the answer to the button first, then the music: the Combox stops what starts before
            asyncio.get_running_loop().call_later(0.5 if key == O.PLAY else 0, lambda: asyncio.ensure_future(self.play(key == O.PLAY)))
        elif key in (O.FORWARD, O.BACKWARD):
            self.skip(1 if key == O.FORWARD else -1)
            if self.pump:
                await self.start(self.source.stream.rtp_channel)

    async def choose(self, new):
        """the owner picks this song on the phone: it is played now"""
        self.songs, self.at = [new, *(x for x in self.songs if x[0] != new[0])], 0
        self.skip(0)
        if self.pump:
            await self.start(self.source.stream.rtp_channel)
        else:
            await self.play()

    async def play(self, on=True):
        """plays or pauses, as the owner does on the phone or the car with its button"""
        S, stream = avrcp.PlayStatus, self.source and self.source.stream
        if not stream:
            return self.phone.note('music: the car has not opened the stream')
        if on and stream.state == avdtp.State.OPEN:
            await stream.start()
        elif not on and stream.state == avdtp.State.STREAMING:
            await stream.stop()
        self.delegate.playback_status = S.PLAYING if on else S.PAUSED
        self.remote.notify_playback_status_changed(self.delegate.playback_status)


class Microphone:
    """this computer's microphone as the car's, open only during a call.  which: "auto" the system's default input, "none" silence, or a device's name or a part
    of it.  Everything that waits is done by a thread of its own: macOS asks the user at the first call, and opening lasts until the answer"""
    RATE, KEPT = 11025, 2 * 11025 * 3 // 10                      # bytes kept for the emulator: 0.3 s

    def __init__(self, which: str = 'none'):
        self.which, self.on, self.sound, self.lock = which, None, bytearray(), threading.Lock()

    def open(self):
        self.close()
        if self.which != 'none':
            self.on = threading.Event()                          # this call; set at its end
            threading.Thread(target=self.listen, args=(self.on,), daemon=True).start()

    def close(self):
        if self.on:
            self.on.set()
            self.on = None
        with self.lock:
            self.sound.clear()

    def got(self, data: bytes):
        """the computer's clock is not the emulator's: what is too much goes"""
        with self.lock:
            self.sound += data
            if len(self.sound) > self.KEPT:
                del self.sound[:len(self.sound) - self.KEPT // 2]

    def take(self, n: int) -> array.array:
        """the next n samples; silence for what is not there"""
        with self.lock:
            part = bytes(self.sound[:2 * n])
            del self.sound[:2 * n]
        return array.array('h', part.ljust(2 * n, b'\0'))

    def listen(self, over: threading.Event):
        seen = [0, False]                                        # samples, one of them not 0

        def got(data, frames, *_):
            if not over.is_set():
                data = bytes(data)
                seen[0], seen[1] = seen[0] + frames, seen[1] or any(data)
                self.got(data)
        try:
            import sounddevice                                   # OSError: no PortAudio on this computer
            sounddevice._terminate()                             # its list of devices is from its start; a headset may have come since
            sounddevice._initialize()
            name = None if self.which == 'auto' else self.which
            with sounddevice.RawInputStream(samplerate=self.RATE, channels=1, dtype='int16', device=name, callback=got):
                if over.is_set():
                    return                                       # allowed only after the call
                console.say('The caller hears your microphone (%s) until the call ends.' % sounddevice.query_devices(name, 'input')['name'])
                if not over.wait(3) and not seen[1]:
                    console.warn('The microphone gives only silence%s' % (': allow it for the program you started cic in (System Settings, Privacy & Security, Microphone).'
                                                                         if seen[0] and sys.platform == 'darwin' else '.'))
                over.wait()
        except ImportError:
            console.warn("The caller hears silence: your microphone needs sounddevice: pip install 'sounddevice>=0.5,<1'")
        except Exception as e:                                   # no input, none of this name, none for this rate
            console.warn('The caller hears silence: the microphone does not open: %s' % e)


class CallSound:
    """the sound of a call, on the line between the Bluetooth chip and the Combox's sound hardware (QEMU 0043, "callsound"): 11025 Hz, 16 bits.
    For every sample of the driver's voice that comes, two go back: the car's microphone and the other end of the call.  The other end is heard only
    while the phone has a call and the channel for the voices is open.  What the phone hears of the last call is in the file `heard`"""
    RATE = 11025
    VOICE = os.path.join(os.path.dirname(os.path.abspath(__file__)), 'combox_voice.wav')

    def __init__(self, phone, heard: str, microphone: Microphone):
        self.phone, self.heard, self.file, self.at = phone, heard, None, 0
        with wave.open(self.VOICE) as w:
            self.voice = array.array('h', w.readframes(w.getnframes()))      # what the other end says, over and over
        self.microphone = microphone

    def part(self, sound, n):
        return array.array('h', (sound[i % len(sound)] for i in range(self.at, self.at + n))) if sound else array.array('h', bytes(2 * n))

    def call(self) -> bool:
        call = self.phone.call
        on = bool(call and call.status == hfp.CallInfoStatus.ACTIVE and self.phone.device.sco_links)
        if on and not self.file:
            self.file, self.at = wave.open(self.heard, 'wb'), 0
            self.file.setparams((1, 2, self.RATE, 0, 'NONE', None))
            self.microphone.open()
        elif self.file and not on:
            self.file.close()
            self.file = None
            self.microphone.close()
        return on

    async def run(self, port: int):
        while True:
            try:
                reader, writer = await asyncio.open_connection('127.0.0.1', port)
                break
            except OSError:
                await asyncio.sleep(0.1)
        try:
            while True:
                said = await reader.readexactly(2)
                said += await reader.read(8192)
                if len(said) % 2:
                    said += await reader.readexactly(1)
                n, on = len(said) // 2, self.call()
                if on:
                    self.file.writeframes(said)
                both = array.array('h', bytes(4 * n))
                both[0::2], both[1::2] = self.microphone.take(n), self.part(self.voice if on else None, n)
                self.at += n
                writer.write(both.tobytes())
        except (asyncio.IncompleteReadError, ConnectionError):
            pass                                                 # the emulator ended
        finally:
            self.microphone.close()


class PhoneDevice(Device):
    """a Bumble device that knows its PIN: the car asks for it before there is a connection"""
    pin = '0000'

    def services(self, pattern):
        """the services in which every UUID of the pattern is found; Bumble takes any of them, and the car then reads the wrong one's version"""
        return {handle: service for handle, service in self.sdp_service_records.items()
                if all(any(sdp.ServiceAttribute.is_uuid_in_value(u.value, a.value) for a in service) for u in pattern.value)}

    def on_pin_code_request(self, address):
        pin = self.pin.encode()
        asyncio.get_running_loop().create_task(self.host.send_sync_command(
            hci.HCI_PIN_Code_Request_Reply_Command(bd_addr=address, pin_code_length=len(pin), pin_code=pin.ljust(16, b'\0'))))


class Phone:
    """a phone with hands-free calls.  `calls`: what happened, in words"""
    def __init__(self, link, songs=(), address='02:00:00:00:0F:01', name='Emulator phone'):
        self.name, self.keys, self.events, self.ag, self.connection, self.call, self.ringing = name, {}, [], None, None, None, None
        self.held = False                                        # its music waits for the end of a call
        self.link = link
        chip = Chip('phone', link=link, public_address=address)
        self.device = PhoneDevice(host=Host(chip, AsyncPipeSink(chip)), config=DeviceConfiguration(
            name=name, address=hci.Address(address), class_of_device=0x5A020C, le_enabled=False, classic_enabled=True, classic_ssp_enabled=False, classic_sc_enabled=False))
        self.music = Music(self, list(songs) or [song()])
        self.device.sdp_server.match_services = self.device.services
        f, i = hfp.AgFeature, hfp.AgIndicatorState
        self.config = hfp.AgConfiguration(
            supported_ag_features=[f.REJECT_CALL, f.ENHANCED_CALL_STATUS, f.THREE_WAY_CALLING],
            supported_ag_indicators=[i.service(), i.call(), i.callsetup(), i.callheld(), i.signal(), i.roam(), i.battchg()],
            supported_hf_indicators=[], supported_audio_codecs=[hfp.AudioCodec.CVSD],
            supported_ag_call_hold_operations=[hfp.CallHoldOperation.RELEASE_ALL_HELD_CALLS, hfp.CallHoldOperation.RELEASE_ALL_ACTIVE_CALLS,
                                               hfp.CallHoldOperation.HOLD_ALL_ACTIVE_CALLS])

    def note(self, what):
        log.info('PHONE %s', what)
        self.events.append(what)

    async def start(self):
        async def key(address):
            return self.keys.get(address)
        self.device.host.link_key_provider = key
        self.device.host.on('link_key', lambda address, key, kind: (self.keys.__setitem__(address, key), self.note('paired')))
        self.device.on('connection', self.connected)
        await self.device.power_on()
        channel = rfcomm.Server(self.device).listen(self.hands_free)
        self.device.sdp_service_records = {0x10001: hfp.make_ag_sdp_records(0x10001, channel, self.config, hfp.ProfileVersion.V1_5)}
        self.music.listen(self.device)

    def connected(self, connection):
        self.connection = connection
        self.note('connected')
        connection.on('disconnection', self.disconnected)

    def disconnected(self, reason):
        self.note('disconnected')
        self.music.source = None

    async def search(self) -> dict:
        """the visible devices: address -> name"""
        found, done = [], asyncio.Event()
        self.device.on('inquiry_result', lambda address, *_: found.append(address))
        self.device.host.on('inquiry_complete', done.set)
        await self.device.start_discovery(auto_restart=False)
        await asyncio.wait_for(done.wait(), 10)
        return {str(a).removesuffix('/P'): await self.device.request_remote_name(a) for a in found}

    async def visit(self):
        """as a phone whose owner adds it to the car: as soon as a car is open for pairing, it asks for a connection, with the passkey PASSKEY"""
        while not self.keys:
            await asyncio.sleep(3)
            if not any(c.classic_scan_enable & 1 for c in self.link.controllers if c.name == 'chip'):
                continue
            for address, name in (await self.search()).items():
                self.note('wants to pair with "%s", passkey %s' % (name, PASSKEY))
                try:
                    await self.connect(address, PASSKEY)
                except Exception as e:
                    self.note('not paired: %s' % (str(e) or type(e).__name__))
                    await asyncio.sleep(10)

    async def connect(self, address: str, pin: str):
        self.device.pin = pin
        return await self.device.connect(hci.Address(address, hci.Address.PUBLIC_DEVICE_ADDRESS), transport=core.PhysicalTransport.BR_EDR, timeout=30)

    # -- hands-free ---------------------------------------------------------------------------------------------------------------------------
    def hands_free(self, dlc):
        self.ag = ag = HandsFree(dlc, self.config)
        ag.on('slc_complete', self.ready)
        ag.on('dial', self.dial)
        ag.on('answer', self.answer)
        ag.on('hang_up', self.hang_up)
        for indicator, value in ((hfp.AgIndicator.SERVICE, 1), (hfp.AgIndicator.SIGNAL, 4), (hfp.AgIndicator.BATTERY_CHARGE, 5)):
            next(s for s in ag.ag_indicators if s.indicator == indicator).current_status = value

    def ready(self):
        if 'hands-free' not in self.events:
            self.note('hands-free')
        asyncio.get_running_loop().create_task(self.music.connect())

    def show(self, status, direction=None, number=None):
        """the call as the car sees it; None: no call"""
        setup = {hfp.CallInfoStatus.INCOMING: 1, hfp.CallInfoStatus.DIALING: 2, hfp.CallInfoStatus.ALERTING: 3}.get(status, 0)
        if self.ringing:
            self.ringing.cancel()
            self.ringing = None
        loop = asyncio.get_running_loop()
        if status is not None and not self.call:                 # the music stops for a call, and goes on 1 s after it
            self.held = bool(self.music.pump)
            if self.held:
                loop.create_task(self.music.play(False))
        elif status is None and self.held:
            self.held = False
            loop.call_later(1, lambda: loop.create_task(self.music.play()))
        if status is None:
            self.call, self.ag.calls = None, []
        else:
            if not self.call:
                self.call = hfp.CallInfo(index=1, direction=direction, status=status, mode=hfp.CallInfoMode.VOICE, multi_party=hfp.CallInfoMultiParty.NOT_IN_CONFERENCE, number=number, type=129)
            self.call.status, self.ag.calls = status, [self.call]
        self.ag.update_ag_indicator(hfp.AgIndicator.CALL, int(status == hfp.CallInfoStatus.ACTIVE))
        self.ag.update_ag_indicator(hfp.AgIndicator.CALL_SETUP, setup)

    def ring(self, number: str):
        """somebody calls the phone"""
        self.note('ringing: ' + number)
        self.show(hfp.CallInfoStatus.INCOMING, hfp.CallInfoDirection.MOBILE_TERMINATED_CALL, number)

        async def ringing():
            while True:
                self.ag.send_ring()
                if self.ag.cli_notification_enabled:
                    self.ag.send_cli_notification(hfp.CallLineIdentification(number=number, type=129))
                await asyncio.sleep(3)
        self.ringing = asyncio.get_running_loop().create_task(ringing())

    def dial(self, number: str):
        """the car dials: it rings at the other end for 2 s, then somebody answers"""
        number = number.rstrip(';')
        self.note('dialled: ' + number)
        self.show(hfp.CallInfoStatus.DIALING, hfp.CallInfoDirection.MOBILE_ORIGINATED_CALL, number)
        loop = asyncio.get_running_loop()
        loop.call_later(1, lambda: self.call and self.show(hfp.CallInfoStatus.ALERTING))
        loop.call_later(3, lambda: self.call and self.answer())

    def answer(self):
        self.note('call')
        self.show(hfp.CallInfoStatus.ACTIVE)
        asyncio.get_running_loop().create_task(self.voices())

    def hang_up(self):
        self.note('call ended')
        self.show(None)
        for link in list(self.device.sco_links.values()):        # the channel for the voices; the car has room for one
            asyncio.get_running_loop().create_task(link.disconnect())

    async def voices(self):
        """the channel for the voices; the sound itself: CallSound"""
        await self.device.send_async_command(hci.HCI_Enhanced_Setup_Synchronous_Connection_Command(
            connection_handle=self.connection.handle, **hfp.ESCO_PARAMETERS[hfp.DefaultCodecParameters.SCO_CVSD_D1].asdict()))


class Uart:
    """the serial line: H4 packets, a type byte before each"""
    def __init__(self, reader, writer):
        self.reader, self.writer = reader, writer

    def on_packet(self, packet: bytes):                          # from the chip
        self.writer.write(packet)

    async def run(self, chip: Chip, copy):
        try:
            while True:
                kind = await self.reader.readexactly(1)
                if kind[0] not in (hci.HCI_COMMAND_PACKET, hci.HCI_ACL_DATA_PACKET, hci.HCI_SYNCHRONOUS_DATA_PACKET):
                    copy.write(kind)                             # the line opens with a stray byte
                    continue
                head = await self.reader.readexactly(4 if kind[0] == hci.HCI_ACL_DATA_PACKET else 3)
                body = await self.reader.readexactly(struct.unpack_from('<H', head, 2)[0] if kind[0] == hci.HCI_ACL_DATA_PACKET else head[2])
                copy.write(kind + head + body)
                if kind[0] != hci.HCI_SYNCHRONOUS_DATA_PACKET:
                    chip.on_packet(kind + head + body)
        except (asyncio.IncompleteReadError, ConnectionError):
            pass                                                 # the emulator ended


async def serve(path: str, address: str, copy, ready, songs=(), line: int = 0, heard: str = '', microphone: str = 'none'):
    """the chip on the serial line of the emulator, the socket `path`; what the Combox sends also goes to the file `copy`; ready(phone) when it runs.
    line: TCP port of the chip's line for the sound of calls; heard: file for what the phone hears; microphone: see Microphone"""
    while True:
        try:
            reader, writer = await asyncio.open_unix_connection(path)
            break
        except OSError:
            await asyncio.sleep(0.1)
    uart, link = Uart(reader, writer), LocalLink()
    chip = Chip('chip', link=link, public_address=address)
    chip.host = uart
    phone = Phone(link, songs)
    phone.sound = CallSound(phone, heard, Microphone(microphone))
    await phone.start()
    ready(phone)
    line = asyncio.get_running_loop().create_task(phone.sound.run(line))
    await uart.run(chip, copy)
