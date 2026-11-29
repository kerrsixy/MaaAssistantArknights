// <copyright file="ForkUpdateChannel.cs" company="MaaAssistantArknights">
// Part of the MaaWpfGui project, maintained by the MaaAssistantArknights team (Maa Team)
// Copyright (C) 2021-2026 MaaAssistantArknights Contributors
//
// This program is free software: you can redistribute it and/or modify
// it under the terms of the GNU Affero General Public License v3.0 only as published by
// the Free Software Foundation, either version 3 of the License, or
// any later version.
//
// This program is distributed in the hope that it will be useful,
// but WITHOUT ANY WARRANTY
// </copyright>

#nullable enable

using System;
using System.Collections.Generic;
using System.Globalization;
using System.IO;
using System.Threading.Tasks;
using MaaWpfGui.Constants;
using Newtonsoft.Json;
using Newtonsoft.Json.Linq;
using Semver;
using Serilog;

namespace MaaWpfGui.Helper;

internal static class ForkUpdateChannel
{
    private const string MetadataFile = "BUILD-INFO.json";
    private const string Repository = "kerrsixy/MaaAssistantArknights";
    private const string ReleaseTagMarker = "-blackflow-progress-";
    private static readonly ILogger _logger = Log.ForContext(typeof(ForkUpdateChannel));
    private static readonly Lazy<string?> _installedTag = new(() => ReadReleaseTag(PathsHelper.BaseDir));

    public static string? InstalledTag => _installedTag.Value;

    public static bool IsForkRepository(string owner, string name) =>
        string.Equals($"{owner}/{name}", Repository, StringComparison.OrdinalIgnoreCase);

    public static bool IsForkReleaseTag(string? tag) => TryParseReleaseTag(tag, out _, out _, out _);

    public static bool IsNewerRelease(string installed, string available)
    {
        if (!TryParseReleaseTag(installed, out var installedVersion, out var installedDate, out var installedRevision) ||
            !TryParseReleaseTag(available, out var availableVersion, out var availableDate, out var availableRevision))
        {
            return false;
        }

        var versionOrder = (availableVersion.Major, availableVersion.Minor, availableVersion.Patch)
            .CompareTo((installedVersion.Major, installedVersion.Minor, installedVersion.Patch));
        return versionOrder > 0 ||
               (versionOrder == 0 && (availableDate, availableRevision).CompareTo((installedDate, installedRevision)) > 0);
    }

    public static string? ReadReleaseTag(string directory)
    {
        string file = Path.Combine(directory, MetadataFile);
        if (!File.Exists(file))
        {
            return null;
        }

        try
        {
            string? tag = JObject.Parse(File.ReadAllText(file)).Value<string>("tag");
            return IsForkReleaseTag(tag) ? tag : null;
        }
        catch (Exception ex) when (ex is IOException or UnauthorizedAccessException or JsonException)
        {
            _logger.Warning("Could not read fork release metadata: {ExceptionType}", ex.GetType().Name);
            return null;
        }
    }

    public static async Task<JObject?> GetLatestReleaseAsync()
    {
        string? response = await Instances.HttpService.GetStringAsync(
            new Uri($"{MaaUrls.GitHubApi}/repos/{Repository}/releases/latest"),
            new Dictionary<string, string> { ["Accept"] = "application/vnd.github+json", ["User-Agent"] = "MaaWpfGui" })
            .ConfigureAwait(false);
        if (response is not null)
        {
            try
            {
                var release = JObject.Parse(response);
                return !release.Value<bool>("draft") && !release.Value<bool>("prerelease") &&
                       IsForkReleaseTag(release.Value<string>("tag_name"))
                    ? release
                    : null;
            }
            catch (JsonException)
            {
                _logger.Warning("Fork release metadata was not a release object.");
                return null;
            }
        }

        // A shared GitHub API rate limit should still allow checking which
        // fork release is current. Only the API yields verified asset metadata.
        try
        {
            using var page = await Instances.HttpService.GetAsync(
                new Uri($"https://github.com/{Repository}/releases/latest")).ConfigureAwait(false);
            return page.IsSuccessStatusCode ? ReadReleasePage(page.RequestMessage?.RequestUri) : null;
        }
        catch (System.Net.Http.HttpRequestException)
        {
            _logger.Warning("The fork release page could not be reached.");
            return null;
        }
    }

    internal static JObject? ReadReleasePage(Uri? uri)
    {
        if (uri is null || !uri.IsAbsoluteUri || uri.Scheme != Uri.UriSchemeHttps ||
            !uri.Host.Equals("github.com", StringComparison.OrdinalIgnoreCase) ||
            !uri.IsDefaultPort || uri.UserInfo.Length != 0 || uri.Query.Length != 0 || uri.Fragment.Length != 0)
        {
            return null;
        }

        var parts = uri.AbsolutePath.Split('/', StringSplitOptions.RemoveEmptyEntries);
        if (parts.Length != 5 || !IsForkRepository(parts[0], parts[1]) ||
            parts[2] != "releases" || parts[3] != "tag" || !IsForkReleaseTag(parts[4]))
        {
            return null;
        }

        return new JObject { ["tag_name"] = parts[4], ["html_url"] = uri.AbsoluteUri, ["assets"] = new JArray() };
    }

    public static string? GetFullPackageName(string tag, string architecture)
    {
        return TryParseReleaseTag(tag, out var version, out _, out _)
            ? $"MAA-v{version.Major}.{version.Minor}.{version.Patch}-win-{architecture}.zip"
            : null;
    }

    private static bool TryParseReleaseTag(string? tag, out SemVersion version, out DateOnly date, out int revision)
    {
        version = null!;
        date = default;
        revision = 0;
        if (tag is null)
        {
            return false;
        }

        int markerOffset = tag.IndexOf(ReleaseTagMarker, StringComparison.Ordinal);
        if (markerOffset < 0 || !SemVersion.TryParse(tag, SemVersionStyles.AllowLowerV, out var parsed) || parsed is null)
        {
            return false;
        }

        var suffix = tag.AsSpan(markerOffset + ReleaseTagMarker.Length);
        if (suffix.Length <= 10 || suffix[8] != '-' || suffix[9] != 'r' ||
            !DateOnly.TryParseExact(suffix[..8], "yyyyMMdd", CultureInfo.InvariantCulture, DateTimeStyles.None, out date) ||
            !int.TryParse(suffix[10..], NumberStyles.None, CultureInfo.InvariantCulture, out revision))
        {
            return false;
        }

        version = parsed;
        return true;
    }
}
