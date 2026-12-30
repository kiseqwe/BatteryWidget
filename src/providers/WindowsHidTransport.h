#pragma once

#include "providers/IHidTransport.h"

namespace bw {

class WindowsHidTransport : public IHidTransport {
public:
    QList<HidNodeInfo> enumerateNodes() override;
    std::unique_ptr<IHidHandle> openNode(const QString &devPath, int *errnoOut = nullptr) override;
};

} // namespace bw
