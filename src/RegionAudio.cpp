#include "RegionAudio.h"
#include "AiffAudio.h"
#include "Mp3Track.h"
#include "PcmCache.h"
#include "SurroundChannels.h"
#include "WindowsAudio.h"

namespace cratesnip
{

bool canReadRegion (const juce::AudioFormatReader* reader, FrameRange region)
{
    return reader != nullptr && isSupportedChannelCount (reader->numChannels)
           && aiffDecodingError (*reader).isEmpty() && ! region.isEmpty()
           && region.getStart() >= 0 && region.getEnd() <= reader->lengthInSamples;
}

std::unique_ptr<juce::AudioFormatReader> makeRegionReader (std::unique_ptr<juce::AudioFormatReader> reader,
                                                         FrameRange region)
{
    if (! canReadRegion (reader.get(), region))
        return {};

    auto section = std::make_unique<juce::AudioSubsectionReader> (reader.get(), region.getStart(),
                                                                region.getLength(), true);
    reader.release();
    return section;
}

bool hasGuessedWavLayout (const juce::AudioFormatReader& reader)
{
    return (reader.numChannels == 7 || reader.numChannels == 8)
           && reader.getFormatName() == juce::WavAudioFormat().getFormatName()
           && reader.metadataValues.getValue ("ChannelMask", {}).isEmpty();
}

namespace
{

// For decoders with nothing to fall back on.
OpenResult openedOrFailed (CachedReader decoded, const juce::String& decoder, const TrackSource& source)
{
    if (decoded.reader == nullptr)
        return OpenResult::failed ({ decoder, std::move (decoded.error) });
    return OpenResult::opened ({ trimToRealAudio (std::move (decoded.reader), source.gapless) });
}

#if JUCE_USE_WINDOWS_MEDIA_FORMAT
OpenResult openWindowsMedia (juce::AudioFormat& format, TrackSource& source)
{
    return openedOrFailed (openWindowsMediaReader (format, std::move (source.stream), source.version, source.cancelled),
                           format.getFormatName(), source);
}
#endif

OpenResult openAiff (juce::AudioFormat& format, TrackSource& source)
{
    // A truncated SSND can leave JUCE without a sound-data offset despite a valid COMM.
    if (! countAiffSoundBytes (*source.stream, source.cancelled))
        return OpenResult::failed ({ format.getFormatName(), source.isCancelled() ? "Export cancelled." : damagedAiff });

    auto reader = source.createReader (format);
    if (reader == nullptr)
        return OpenResult::tryNext();
    if (auto error = aiffDecodingError (*reader); error.isNotEmpty())
        return OpenResult::failed ({ reader->getFormatName(), std::move (error) });
    return OpenResult::opened ({ trimToRealAudio (std::move (reader), source.gapless) });
}

OpenResult openGeneral (juce::AudioFormat& format, TrackSource& source)
{
    auto reader = source.createReader (format);
    if (reader == nullptr)
        return OpenResult::tryNext();
    return OpenResult::opened ({ trimToRealAudio (reorderSurroundChannels (format, std::move (reader)), source.gapless) });
}

OpenResult openWithFormat (juce::AudioFormat& format, TrackSource& source, [[maybe_unused]] const CutRequest* cuts)
{
   #if JUCE_USE_MP3AUDIOFORMAT
    if (dynamic_cast<juce::MP3AudioFormat*> (&format) != nullptr)
        return cuts != nullptr ? openMp3Cuts (format, source, *cuts) : openWholeMp3 (format, source);
   #endif
   #if JUCE_USE_WINDOWS_MEDIA_FORMAT
    // Windows Media is registered last, including as a fallback for MP3.
    if (dynamic_cast<juce::WindowsMediaAudioFormat*> (&format) != nullptr)
        return openWindowsMedia (format, source);
   #endif
    if (dynamic_cast<juce::AiffAudioFormat*> (&format) != nullptr)
        return openAiff (format, source);
    return openGeneral (format, source);
}

// Only MP3 decodes the cuts on their own. Every other decoder opens the whole track.
OpenResult tryDecoders (juce::AudioFormatManager& formats, TrackSource& source, const CutRequest* cuts)
{
    if (! source.stream->setPosition (0))
        return OpenResult::failed();
    if (hasAacCandidateExtension (source.file))
        return openedOrFailed (openAacReader (source.file, std::move (source.stream), source.cancelled), aacDecoderName, source);

    // Keep JUCE's file-based decoder order, but decode from the verified file handle.
    for (auto* format : formats)
    {
        if (! format->canHandleFile (source.file))
            continue;
        if (! source.stream->setPosition (0))
            return OpenResult::failed();
        auto result = openWithFormat (*format, source, cuts);
        if (result.status != OpenResult::Status::tryNext)
            return result;
    }
    return OpenResult::failed();
}

TrackAudio openVerifiedTrack (juce::AudioFormatManager& formats, const juce::File& file,
                              std::unique_ptr<SourceFileAccess> stream, const SourceVersion& version,
                              const CutRequest* cuts, const std::atomic_bool* cancelled, AudioOpenError* failure)
{
    auto gapless = readGaplessInfo (*stream, file);
    TrackSource source { file, std::move (stream), version, std::move (gapless), cancelled };
    auto result = tryDecoders (formats, source, cuts);

    // Decoders can't tell a damaged file from one that changed or went offline while they were reading it.
    if (result.status == OpenResult::Status::failed && ! source.isCancelled())
        if (const SourceFileAccess current (file, SourceFileAccess::Sharing::allowWriters); current.version() != version)
            result.error = { {}, sourceAccessError (current) };

    if (failure != nullptr && result.error.message.isNotEmpty())
        *failure = std::move (result.error);
    return std::move (result.audio);
}

} // namespace

std::unique_ptr<juce::AudioFormatReader> openTrackReader (juce::AudioFormatManager& formats, const juce::File& file,
                                                        std::unique_ptr<SourceFileAccess> stream, const SourceVersion& version,
                                                        const std::atomic_bool* cancelled, AudioOpenError* failure)
{
    return openVerifiedTrack (formats, file, std::move (stream), version, nullptr, cancelled, failure).reader;
}

TrackAudio openTrackCuts (juce::AudioFormatManager& formats, const juce::File& file,
                          std::unique_ptr<SourceFileAccess> stream, const SourceVersion& version,
                          const CutRequest& cuts, const std::atomic_bool* cancelled, AudioOpenError* failure)
{
    return openVerifiedTrack (formats, file, std::move (stream), version, &cuts, cancelled, failure);
}

std::unique_ptr<juce::AudioFormatReader> openAudioReader (juce::AudioFormatManager& formats, const juce::File& file,
                                                         const std::atomic_bool* cancelled, AudioOpenError* failure)
{
    if (failure != nullptr)
        *failure = {};

    const auto sharing = hasAacCandidateExtension (file) ? SourceFileAccess::Sharing::blockWriters : SourceFileAccess::Sharing::allowWriters;
    auto stream = std::make_unique<SourceFileAccess> (file, sharing);
    const auto version = stream->version();
    if (! version)
    {
        if (failure != nullptr)
            failure->message = sourceAccessError (*stream);
        return {};
    }
    return openTrackReader (formats, file, std::move (stream), *version, cancelled, failure);
}

AudioOpenError describeAudioOpenFailure (const juce::AudioFormatManager& formats, const juce::File& file,
                                        const juce::AudioFormatReader* unusableReader)
{
    if (unusableReader != nullptr)
        return { unusableReader->getFormatName(),
                 "Could not open a usable audio stream.\nReader used " + unusableReader->getFormatName() + "." };

    juce::StringArray candidates;
    if (hasAacCandidateExtension (file))
        candidates.add (aacDecoderName);
    else
        for (auto* format : formats)
            if (format->canHandleFile (file))
                candidates.addIfNotAlreadyThere (format->getFormatName());

    const auto extension = file.getFileExtension().toLowerCase();
    if (candidates.isEmpty())
    {
        if (extension.isEmpty())
            return { {}, "CrateSnip needs a file extension to choose an audio decoder." };
        return { {}, "CrateSnip has no decoder for " + extension + " files." };
    }

    const auto names = candidates.joinIntoString (", ");
    return { names, "Could not decode this " + extension + " file.\nTried " + names + "." };
}

} // namespace cratesnip
