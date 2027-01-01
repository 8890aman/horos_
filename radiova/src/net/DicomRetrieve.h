#pragma once

#include "../core/DicomNetworkClient.h"
#include "PacsNodes.h"

#include <QString>

#include <functional>

// received is how many images have arrived. remaining is how many the PACS
// still has to send, or -1 when that number is not known yet.
using RetrieveProgress = std::function<void(int received, int remaining)>;

// Retrieve helpers used by Query/Retrieve. C-MOVE to a running listener
// does not open a second storage port. C-GET and WADO write into outputDirectory.
class DicomRetrieve
{
public:
    static bool moveStudyToAe(const DicomNode &node, const RetrieveTarget &target,
                              const QString &destinationAe, QString *errorMessage = nullptr,
                              int localPort = 11112, const RetrieveProgress &progress = {});
    static bool getStudy(const DicomNode &node, const RetrieveTarget &target,
                         const QString &outputDirectory, QString *errorMessage = nullptr,
                         const RetrieveProgress &progress = {});
    static bool retrieveWado(const PacsNode &node, const RetrieveTarget &target,
                             const QString &outputDirectory, QString *errorMessage = nullptr,
                             const RetrieveProgress &progress = {});
};
