#include "ConvertedOriginals.h"
#include "fs.hpp"       // thin_io
#include "qt_paths.hpp" // thin_io

DISABLE_COMPILER_WARNINGS
#include <QObject>
RESTORE_COMPILER_WARNINGS

#include <array>
#include <cstddef>
#include <cstdint>
#include <map>
#include <optional>
#include <utility>

namespace BatchConvert {

namespace {

// Ordered, unlike entry_identity
using FileKey = std::pair<thin_io::filesystem_identity, std::array<uint8_t, 16>>;

// Empty when the file is missing or cannot be examined
std::optional<thin_io::entry_metadata> examineFile(const QString& path)
{
	const auto metadata = thin_io::get_entry_metadata(thin_io::native_path(path).data(), thin_io::link_behavior::follow);
	return metadata ? std::optional{ *metadata } : std::nullopt;
}

// Empty on a filesystem without file identities
std::optional<FileKey> fileKey(const thin_io::entry_metadata& file)
{
	return file.identity ? std::optional{ FileKey{ file.identity->filesystem, file.identity->entry } } : std::nullopt;
}

bool isUnchangedSinceRead(const thin_io::entry_metadata& original, const TargetResult& result)
{
	const auto times = thin_io::get_times(thin_io::native_path(result.target.sourcePath).data());
	return times && times->last_write == result.sourceModified && original.logical_size == static_cast<uint64_t>(result.sourceBytes);
}

} // namespace

ConvertedOriginals findConvertedOriginals(const std::vector<TargetResult>& results)
{
	std::vector<std::optional<thin_io::entry_metadata>> outputs(results.size());
	std::map<FileKey, int> outputCounts;
	bool allOutputsIdentified = true;
	for (size_t i = 0; i < results.size(); ++i)
	{
		if (results[i].ending != Ending::Written)
			continue;
		outputs[i] = examineFile(results[i].target.targetPath);
		if (!outputs[i])
			continue;
		if (const std::optional<FileKey> key = fileKey(*outputs[i]))
			++outputCounts[*key];
		else
			allOutputsIdentified = false;
	}

	ConvertedOriginals originals;
	for (size_t i = 0; i < results.size(); ++i)
	{
		const TargetResult& result = results[i];
		if (result.ending != Ending::Written || !result.problem.isEmpty() || result.target.replacesSource)
			continue;

		const std::optional<thin_io::entry_metadata> original = examineFile(result.target.sourcePath);
		const std::optional<FileKey> originalKey = original ? fileKey(*original) : std::nullopt;
		const std::optional<FileKey> outputKey = outputs[i] ? fileKey(*outputs[i]) : std::nullopt;
		QString reason;
		if (!outputs[i])
			reason = QObject::tr("its converted image cannot be found");
		else if (outputKey && outputCounts.at(*outputKey) > 1)
			reason = QObject::tr("another image of the batch was saved to the same file");
		else if (!original)
			reason = QObject::tr("it cannot be found");
		else if (!allOutputsIdentified || !originalKey || outputCounts.contains(*originalKey))
			reason = QObject::tr("it may be the same file as a converted image");
		else if (!isUnchangedSinceRead(*original, result))
			reason = QObject::tr("it was changed during the conversion");

		if (reason.isEmpty())
			originals.deletable.push_back(result.target.sourcePath);
		else
			originals.kept.push_back({ result.target.sourcePath, reason });
	}
	return originals;
}

} // namespace BatchConvert
