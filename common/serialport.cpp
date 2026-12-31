// common/serialport.cpp
#include "serialport.h"

#include "CSerialPort/SerialPort.h"
#include "CSerialPort/SerialPortInfo.h"

SerialPortClass::SerialPortClass() = default;

SerialPortClass::~SerialPortClass()
{
    Close();
}

std::vector<SerialPortInfo> SerialPortClass::Enumerate()
{
    std::vector<SerialPortInfo> ports;
    for (const auto& info : itas109::CSerialPortInfo::availablePortInfos()) {
        SerialPortInfo port;
        port.name = info.portName;
        port.description = info.description;
        port.hardware_id = info.hardwareId;
        port.display_name = port.description.empty() ? port.name : port.description;
        ports.push_back(port);
    }
    return ports;
}

bool SerialPortClass::Open(const char* device, int baud, SerialParity parity,
                           int wordlen, int stopbits, SerialFlowControl flowcontrol)
{
    if (!device || !*device || baud <= 0) {
        return false;
    }

    Close();

    itas109::Parity cs_parity = itas109::ParityNone;
    switch (parity) {
        case SerialParity::Even: cs_parity = itas109::ParityEven; break;
        case SerialParity::Odd: cs_parity = itas109::ParityOdd; break;
        case SerialParity::Mark: cs_parity = itas109::ParityMark; break;
        case SerialParity::Space: cs_parity = itas109::ParitySpace; break;
        default: cs_parity = itas109::ParityNone; break;
    }

    itas109::DataBits cs_bits = itas109::DataBits8;
    switch (wordlen) {
        case 5: cs_bits = itas109::DataBits5; break;
        case 6: cs_bits = itas109::DataBits6; break;
        case 7: cs_bits = itas109::DataBits7; break;
        default: cs_bits = itas109::DataBits8; break;
    }

    itas109::StopBits cs_stopbits = stopbits == 2 ? itas109::StopTwo : itas109::StopOne;

    itas109::FlowControl cs_flow = itas109::FlowNone;
    switch (flowcontrol) {
        case SerialFlowControl::Hardware: cs_flow = itas109::FlowHardware; break;
        case SerialFlowControl::Software: cs_flow = itas109::FlowSoftware; break;
        default: cs_flow = itas109::FlowNone; break;
    }

    Port = std::make_unique<itas109::CSerialPort>();
    Port->setOperateMode(itas109::AsynchronousOperate);
    Port->init(device, baud, cs_parity, cs_bits, cs_stopbits, cs_flow);
    if (!Port->open()) {
        Port.reset();
        return false;
    }
    return true;
}

void SerialPortClass::Close()
{
    if (Port) {
        Port->close();
        Port.reset();
    }
}

int SerialPortClass::Read(unsigned char* dest, int buffer_len)
{
    if (!Port || !Port->isOpen()) {
        return -1;
    }
    return Port->readData(dest, buffer_len);
}

int SerialPortClass::Write(const unsigned char* buf, int len)
{
    if (!Port || !Port->isOpen()) {
        return -1;
    }
    return Port->writeData(buf, len);
}

void SerialPortClass::Flush()
{
    if (Port && Port->isOpen()) {
        Port->flushBuffers();
    }
}

bool SerialPortClass::GetDTR() const
{
    // CSerialPort exposes no signal getters.
    return false;
}

void SerialPortClass::SetDTR(bool state)
{
    if (Port && Port->isOpen()) {
        Port->setDtr(state);
    }
}

bool SerialPortClass::GetRTS() const
{
    // CSerialPort exposes no signal getters.
    return false;
}

void SerialPortClass::SetRTS(bool state)
{
    if (Port && Port->isOpen()) {
        Port->setRts(state);
    }
}

bool SerialPortClass::CTS() const
{
    // CSerialPort exposes no signal getters.
    return false;
}

bool SerialPortClass::DSR() const
{
    // CSerialPort exposes no signal getters.
    return false;
}

bool SerialPortClass::RI() const
{
    // CSerialPort exposes no signal getters.
    return false;
}

bool SerialPortClass::CD() const
{
    // CSerialPort exposes no signal getters.
    return false;
}

bool SerialPortClass::IsOpen() const
{
    return Port && Port->isOpen();
}
