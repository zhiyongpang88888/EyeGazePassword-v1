#include "palmprint/evaluation/metrics.h"

#include <QJsonArray>
#include <QSet>

#include <algorithm>
#include <cmath>
#include <limits>

namespace palmprint::evaluation {

VerificationMetrics Metrics::verification(const std::vector<VerificationScore>& scores) {
    VerificationMetrics result;
    std::vector<double> thresholds{0.0, 1.0};
    for (const auto& item : scores) {
        if (!std::isfinite(item.score) || item.score < 0.0 || item.score > 1.0) {
            result.errorMessage = QStringLiteral("验证分数必须是 [0,1] 内有限值。");
            return result;
        }
        item.genuine ? ++result.genuineCount : ++result.impostorCount;
        thresholds.push_back(item.score);
        thresholds.push_back(std::nextafter(item.score, 1.0));
    }
    if (result.genuineCount == 0 || result.impostorCount == 0) {
        result.errorMessage = QStringLiteral("ROC/FAR/FRR/EER 同时需要 genuine 与 impostor 分数。");
        return result;
    }
    std::sort(thresholds.begin(), thresholds.end());
    thresholds.erase(std::unique(thresholds.begin(), thresholds.end()), thresholds.end());
    double closest = std::numeric_limits<double>::infinity();
    for (double threshold : thresholds) {
        int falseAccept = 0;
        int falseReject = 0;
        for (const auto& item : scores) {
            if (item.genuine && item.score < threshold) ++falseReject;
            if (!item.genuine && item.score >= threshold) ++falseAccept;
        }
        RocPoint point;
        point.threshold = threshold;
        point.far = static_cast<double>(falseAccept) / result.impostorCount;
        point.frr = static_cast<double>(falseReject) / result.genuineCount;
        point.trueAcceptRate = 1.0 - point.frr;
        result.roc.push_back(point);
        const double difference = std::abs(point.far - point.frr);
        if (difference < closest ||
            (difference == closest && point.threshold < result.eerThreshold)) {
            closest = difference;
            result.eer = (point.far + point.frr) / 2.0;
            result.eerThreshold = point.threshold;
        }
    }
    result.valid = true;
    return result;
}

IdentificationMetrics Metrics::identification(
    const std::vector<IdentificationProbe>& probes, double unknownThreshold) {
    IdentificationMetrics result;
    if (!std::isfinite(unknownThreshold) || unknownThreshold < 0.0 || unknownThreshold > 1.0) {
        result.errorMessage = QStringLiteral("未知拒绝阈值必须位于 [0,1]。");
        return result;
    }
    int rank1Correct = 0;
    int top3Correct = 0;
    int unknownRejected = 0;
    QSet<QString> probeKeys;
    for (const auto& probe : probes) {
        if (probe.probeKey.isEmpty() || probeKeys.contains(probe.probeKey) ||
            (probe.known && probe.expectedIdentityKey.isEmpty()) || probe.candidates.empty()) {
            result.errorMessage = QStringLiteral("识别 fixture 含空/重复 probe、空身份或空候选。");
            return result;
        }
        probeKeys.insert(probe.probeKey);
        auto candidates = probe.candidates;
        for (const auto& candidate : candidates) {
            if (candidate.identityKey.isEmpty() || !std::isfinite(candidate.score) ||
                candidate.score < 0.0 || candidate.score > 1.0) {
                result.errorMessage = QStringLiteral("识别候选含非法身份或分数。");
                return result;
            }
        }
        std::stable_sort(candidates.begin(), candidates.end(), [](const auto& left, const auto& right) {
            if (left.score != right.score) return left.score > right.score;
            return left.identityKey < right.identityKey;
        });
        if (probe.known) {
            ++result.knownProbeCount;
            if (candidates.front().identityKey == probe.expectedIdentityKey) ++rank1Correct;
            const std::size_t top = std::min<std::size_t>(3, candidates.size());
            for (std::size_t index = 0; index < top; ++index) {
                if (candidates[index].identityKey == probe.expectedIdentityKey) {
                    ++top3Correct;
                    break;
                }
            }
        } else {
            ++result.unknownProbeCount;
            if (candidates.front().score < unknownThreshold) ++unknownRejected;
        }
    }
    if (result.knownProbeCount == 0 || result.unknownProbeCount == 0) {
        result.errorMessage = QStringLiteral("Rank-k 与未知拒绝评测需要 known 和 unknown probe。");
        return result;
    }
    result.rank1 = static_cast<double>(rank1Correct) / result.knownProbeCount;
    result.top3 = static_cast<double>(top3Correct) / result.knownProbeCount;
    result.unknownRejectionRate = static_cast<double>(unknownRejected) / result.unknownProbeCount;
    result.valid = true;
    return result;
}

LeakageReport Metrics::checkLeakage(const std::vector<DatasetSample>& samples) {
    LeakageReport report;
    QSet<QString> sampleKeys;
    QHash<QString, QSet<QString>> groupSplits;
    for (const auto& sample : samples) {
        if (sample.sampleKey.isEmpty() || sample.subjectKey.isEmpty() || sample.hand.isEmpty() ||
            sample.sessionKey.isEmpty() || sample.sequenceKey.isEmpty() || sample.split.isEmpty()) {
            report.issues.append(QStringLiteral("数据清单含空的 sample/subject/hand/session/sequence/split 字段。"));
            continue;
        }
        if (sampleKeys.contains(sample.sampleKey)) {
            report.issues.append(QStringLiteral("sample_key 重复：%1").arg(sample.sampleKey));
        }
        sampleKeys.insert(sample.sampleKey);
        const QString group = sample.subjectKey + QLatin1Char('|') + sample.hand +
                              QLatin1Char('|') + sample.sessionKey + QLatin1Char('|') +
                              sample.sequenceKey;
        groupSplits[group].insert(sample.split);
    }
    for (auto iterator = groupSplits.cbegin(); iterator != groupSplits.cend(); ++iterator) {
        if (iterator.value().size() > 1) {
            report.issues.append(QStringLiteral("同一 subject/hand/session/sequence 跨 split：%1")
                                     .arg(iterator.key()));
        }
    }
    report.valid = report.issues.isEmpty() && !samples.empty();
    return report;
}

QJsonObject Metrics::privacySafeSummary(const VerificationMetrics& verification,
                                        const IdentificationMetrics& identification,
                                        const QString& datasetId,
                                        const QString& evidenceKind) {
    QJsonObject root;
    root.insert(QStringLiteral("schema_version"), 1);
    root.insert(QStringLiteral("dataset_id"), datasetId);
    root.insert(QStringLiteral("evidence_kind"), evidenceKind);
    root.insert(QStringLiteral("contains_images_roi_features_or_pii"), false);
    QJsonObject oneToOne;
    oneToOne.insert(QStringLiteral("genuine_count"), verification.genuineCount);
    oneToOne.insert(QStringLiteral("impostor_count"), verification.impostorCount);
    oneToOne.insert(QStringLiteral("eer"), verification.eer);
    oneToOne.insert(QStringLiteral("eer_threshold"), verification.eerThreshold);
    QJsonArray roc;
    for (const auto& point : verification.roc) {
        roc.append(QJsonObject{{QStringLiteral("threshold"), point.threshold},
                               {QStringLiteral("far"), point.far},
                               {QStringLiteral("frr"), point.frr},
                               {QStringLiteral("true_accept_rate"), point.trueAcceptRate}});
    }
    oneToOne.insert(QStringLiteral("roc"), roc);
    root.insert(QStringLiteral("verification"), oneToOne);
    root.insert(QStringLiteral("identification"),
                QJsonObject{{QStringLiteral("known_probe_count"), identification.knownProbeCount},
                            {QStringLiteral("unknown_probe_count"), identification.unknownProbeCount},
                            {QStringLiteral("rank1"), identification.rank1},
                            {QStringLiteral("top3"), identification.top3},
                            {QStringLiteral("unknown_rejection_rate"), identification.unknownRejectionRate}});
    return root;
}

}  // namespace palmprint::evaluation
