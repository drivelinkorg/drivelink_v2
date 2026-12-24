"""Normalize endpoints and find a USB serial adapter by its serial number."""

# The rate of each `link.baud` value (kLinkBaudRates in protocol/link.hpp).
LINK_BAUD_RATES = (115200, 230400, 460800, 921600, 1000000, 1500000, 2000000, 3000000)


def as_endpoint(port_or_endpoint):
    return port_or_endpoint if '://' in port_or_endpoint else f'serial://{port_or_endpoint}'


def is_serial(endpoint):
    return endpoint.startswith('serial://')


def is_vdev(info):
    return info['firmware_version'].endswith('-vdev')


def find_port(usb_serial, usb_id=None):
    from serial.tools.list_ports import comports

    if usb_id is None:
        matches = [port.device for port in comports() if port.serial_number == usb_serial]
    else:
        matches = [port.device for port in comports() if (port.vid, port.pid) == usb_id
                   and (port.serial_number or '').casefold() == usb_serial.casefold()]
    if len(matches) > 1:
        raise AssertionError(('USB serial number matches multiple ports', usb_serial, matches))
    return matches[0] if matches else None
