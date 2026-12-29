#include "palmprint/evaluation/metrics.h"

#include <QCoreApplication>
#include <QFile>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QTextStream>

#include <iostream>

namespace {

QString argumentValue(const QStringList& arguments, const QString& name) {
    const int index = arguments.indexOf(name);
    return index >= 0 && index + 1 < arguments.size() ? arguments[index + 1] : QString{};
}

bool writeBytes(const QString& path, const QByteArray& bytes, QString* error) {
    QFile file(path);
    if (!file.open(QIODevice::WriteOnly | QIODevice::Truncate) || file.write(bytes) != bytes.size()) {
        if (error != nullptr) *error = file.errorString();
        return false;
    }
    return true;
}

}  // namespace

int main(int argc, char* argv[]) {
    QCoreApplication application(argc, argv);
    const QStringList arguments = application.arguments();
    const QString inputPath = argumentValue(arguments, QStringLiteral("--input"));
    const QString jsonPath = argumentValue(arguments, QStringLiteral("--json-output"));
    const QString csvPath = argumentValue(arguments, QStringLiteral("--csv-output"));
    if (inputPath.isEmpty() || jsonPath.isEmpty() || csvPath.isEmpty()) {
        std::cerr << "Usage: palmprint_evaluate --input manifest.json --json-output summary.json "
                     "--csv-output summary.csv\n";
        return 2;
    }
    QFile input(inputPath);
    if (!input.open(QIODevice::ReadOnly)) {
        std::cerr << "Input cannot be read.\n";
        return 3;
    }
    QJsonParseError parseError;
    const QJsonDocument document = QJsonDocument::fromJson(input.readAll(), &parseError);
    if (parseError.error != QJsonParseError::NoError || !document.isObject()) {
        std::cerr << "Input JSON is invalid.\n";
        return 4;
    }
    const QJsonObject root = document.object();
    const QString datasetId = root.value(QStringLiteral("dataset_id")).toString().trimmed();
    const QString evidenceKind = root.value(QStringLiteral("evidence_kind")).toString().trimmed();
    if (datasetId.isEmpty() || evidenceKind.isEmpty()) {
        std::cerr << "dataset_id and evidence_kind are required.\n";
        return 5;
    }
    std::vector<palmprint::evaluation::DatasetSample> samples;
    for (const QJsonValue& value : root.value(QStringLiteral("dataset_samples")).toArray()) {
        const QJsonObject item = value.toObject();
        samples.push_back({item.value(QStringLiteral("sample_key")).toString(),
                           item.value(QStringLiteral("subject_key")).toString(),
                           item.value(QStringLiteral("hand")).toString(),
                           item.value(QStringLiteral("session_key")).toString(),
                           item.value(QStringLiteral("sequence_key")).toString(),
                           item.value(QStringLiteral("split")).toString()});
    }
    const auto leakage = palmprint::evaluation::Metrics::checkLeakage(samples);
    if (!leakage.valid) {
        std::cerr << "Dataset split leakage check failed.\n";
        return 6;
    }
    std::vector<palmprint::evaluation::VerificationScore> verificationScores;
    for (const QJsonValue& value : root.value(QStringLiteral("verification_scores")).toArray()) {
        const QJsonObject item = value.toObject();
        verificationScores.push_back({item.value(QStringLiteral("genuine")).toBool(),
                                      item.value(QStringLiteral("score")).toDouble(-1.0)});
    }
    std::vector<palmprint::evaluation::IdentificationProbe> probes;
    for (const QJsonValue& value : root.value(QStringLiteral("identification_probes")).toArray()) {
        const QJsonObject item = value.toObject();
        palmprint::evaluation::IdentificationProbe probe;
        probe.probeKey = item.value(QStringLiteral("probe_key")).toString();
        probe.expectedIdentityKey = item.value(QStringLiteral("expected_identity_key")).toString();
        probe.known = item.value(QStringLiteral("known")).toBool();
        for (const QJsonValue& candidateValue : item.value(QStringLiteral("candidates")).toArray()) {
            const QJsonObject candidate = candidateValue.toObject();
            probe.candidates.push_back({candidate.value(QStringLiteral("identity_key")).toString(),
                                        candidate.value(QStringLiteral("score")).toDouble(-1.0)});
        }
        probes.push_back(std::move(probe));
    }
    const double unknownThreshold = root.value(QStringLiteral("unknown_threshold")).toDouble(-1.0);
    const auto verification = palmprint::evaluation::Metrics::verification(verificationScores);
    const auto identification = palmprint::evaluation::Metrics::identification(probes, unknownThreshold);
    if (!verification.valid || !identification.valid) {
        std::cerr << "Metric input failed validation.\n";
        return 7;
    }
    const QJsonObject summary = palmprint::evaluation::Metrics::privacySafeSummary(
        verification, identification, datasetId, evidenceKind);
    QString error;
    if (!writeBytes(jsonPath, QJsonDocument(summary).toJson(QJsonDocument::Indented), &error)) {
        std::cerr << "JSON output failed.\n";
        return 8;
    }
    QByteArray csv("dataset_id,evidence_kind,genuine_count,impostor_count,eer,eer_threshold,"
                   "known_probe_count,unknown_probe_count,rank1,top3,unknown_rejection_rate\n");
    QTextStream stream(&csv, QIODevice::Append);
    stream << datasetId << ',' << evidenceKind << ',' << verification.genuineCount << ','
           << verification.impostorCount << ',' << verification.eer << ','
           << verification.eerThreshold << ',' << identification.knownProbeCount << ','
           << identification.unknownProbeCount << ',' << identification.rank1 << ','
           << identification.top3 << ',' << identification.unknownRejectionRate << '\n';
    stream.flush();
    if (!writeBytes(csvPath, csv, &error)) {
        std::cerr << "CSV output failed.\n";
        return 9;
    }
    std::cout << "Evaluation completed; privacy-safe JSON/CSV summaries written.\n";
    return 0;
}
