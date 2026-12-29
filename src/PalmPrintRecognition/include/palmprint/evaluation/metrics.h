#pragma once

#include <QJsonObject>
#include <QString>
#include <QStringList>

#include <vector>

namespace palmprint::evaluation {

struct VerificationScore {
    bool genuine = false;
    double score = 0.0;
};

struct RocPoint {
    double threshold = 0.0;
    double far = 0.0;
    double frr = 0.0;
    double trueAcceptRate = 0.0;
};

struct VerificationMetrics {
    bool valid = false;
    int genuineCount = 0;
    int impostorCount = 0;
    double eer = 0.0;
    double eerThreshold = 0.0;
    std::vector<RocPoint> roc;
    QString errorMessage;
};

struct IdentificationCandidateScore {
    QString identityKey;
    double score = 0.0;
};

struct IdentificationProbe {
    QString probeKey;
    QString expectedIdentityKey;
    bool known = true;
    std::vector<IdentificationCandidateScore> candidates;
};

struct IdentificationMetrics {
    bool valid = false;
    int knownProbeCount = 0;
    int unknownProbeCount = 0;
    double rank1 = 0.0;
    double top3 = 0.0;
    double unknownRejectionRate = 0.0;
    QString errorMessage;
};

struct DatasetSample {
    QString sampleKey;
    QString subjectKey;
    QString hand;
    QString sessionKey;
    QString sequenceKey;
    QString split;
};

struct LeakageReport {
    bool valid = false;
    QStringList issues;
};

class Metrics final {
public:
    static VerificationMetrics verification(const std::vector<VerificationScore>& scores);
    static IdentificationMetrics identification(
        const std::vector<IdentificationProbe>& probes, double unknownThreshold);
    static LeakageReport checkLeakage(const std::vector<DatasetSample>& samples);
    static QJsonObject privacySafeSummary(const VerificationMetrics& verification,
                                          const IdentificationMetrics& identification,
                                          const QString& datasetId,
                                          const QString& evidenceKind);
};

}  // namespace palmprint::evaluation
