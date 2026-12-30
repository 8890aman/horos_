#pragma once

#include "../core/DicomNetworkClient.h"
#include "PacsNodes.h"

#include <QString>

// Retrieve helpers used by Query/Retrieve. C-MOVE to a running listener
// does not open a second storage port. C-GET and WADO write into outputDirectory.
class DicomRetrieve
{
public:
    static bool moveStudyToAe(const DicomNode &node, const RetrieveTarget &target,
                              const QString &destinationAe, QString *errorMessage = nullptr,
                              int localPort = 11112);
    static bool getStudy(const DicomNode &node, const RetrieveTarget &target,
                         const QString &outputDirectory, QString *errorMessage = nullptr);
    static bool retrieveWado(const PacsNode &node, const RetrieveTarget &target,
                             const QString &outputDirectory, QString *errorMessage = nullptr);
};
