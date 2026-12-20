#include "SimpleKmBox.h"

SimpleKmBox::SimpleKmBox(std::unique_ptr<KmBoxDevice> device)
    : device_(std::move(device)) {
}