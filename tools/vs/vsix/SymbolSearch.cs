namespace KppVisualStudio;

using System;
using System.Collections.Generic;
using System.ComponentModel.Composition;
using System.Globalization;
using System.IO;
using System.Linq;
using System.Threading;
using System.Threading.Tasks;
using Microsoft.VisualStudio.Core.Imaging;
using Microsoft.VisualStudio.Imaging;
using Microsoft.VisualStudio.Imaging.Interop;
using Microsoft.VisualStudio.Search.Data;
using Microsoft.VisualStudio.Search.UI.PreviewPanel.Models;
using Microsoft.VisualStudio.Shell;
using Microsoft.VisualStudio.Text;
using Microsoft.VisualStudio.Text.PatternMatching;
using Microsoft.VisualStudio.Threading;
using Microsoft.VisualStudio.Utilities;
using Newtonsoft.Json.Linq;
using StreamJsonRpc;

/// <summary>
/// The program's names in Visual Studio's search window (Edit.GoToAll, Ctrl+T): the server's workspace/symbol. Visual
/// Studio has a search of its own over its language clients, but its window cancels that one before it asks the server
/// for every text after the first, so .kpp names were never found. The language client's is left out
/// (<see cref="RequestLayer"/>), so that a Visual Studio where it works does not list each name twice.
/// </summary>
[Export(typeof(ISearchItemsSourceProvider))]
[Name("kpp symbols")]
[ProducesResultType(CodeSearchResultType.Class)]
[ProducesResultType(CodeSearchResultType.Structure)]
[ProducesResultType(CodeSearchResultType.Enum)]
[ProducesResultType(CodeSearchResultType.EnumItem)]
[ProducesResultType(CodeSearchResultType.Constant)]
[ProducesResultType(CodeSearchResultType.Field)]
[ProducesResultType(CodeSearchResultType.Method)]
[ProducesResultType(CodeSearchResultType.Module)]
[ProducesResultType(CodeSearchResultType.OtherSymbol)]
internal sealed class SymbolSearchProvider : ISearchItemsSourceProvider
{
    [Import]
    internal IPatternMatcherFactory PatternMatchers { get; set; } = null!;

    public ISearchItemsSource CreateItemsSource() => new SymbolSearch(this.PatternMatchers);
}

/// <summary>
/// One search window's searches.
/// </summary>
internal sealed class SymbolSearch : CodeSearchItemsSourceBase
{
    private readonly IPatternMatcherFactory patternMatchers;

    public SymbolSearch(IPatternMatcherFactory patternMatchers) => this.patternMatchers = patternMatchers;

    public override async Task PerformSearchAsync(ISearchQuery searchQuery, ISearchCallback searchCallback, CancellationToken cancellationToken)
    {
        string query = searchQuery.QueryString.Trim();
        JsonRpc? rpc = KppLanguageClient.Rpc;
        if (query.Length == 0)
            return;
        if (rpc is null)
        {
            // (Visual Studio starts the server with the first .kpp file opened: in a kpp solution, that is said.)
            await ThreadHelper.JoinableTaskFactory.SwitchToMainThreadAsync(cancellationToken);
            if (Cell.Current() is not null)
                searchCallback.ReportIncomplete("kpp's names are found once a .kpp file has been opened.");
            return;
        }

        JToken? answer;
        try
        {
            answer = await rpc.InvokeWithParameterObjectAsync<JToken?>("workspace/symbol", new JObject { ["query"] = query }, cancellationToken);
        }
        catch (Exception e) when (e is RemoteInvocationException or ConnectionLostException or ObjectDisposedException)
        {
            // (the next letter's search goes on: this one's failure is in the log)
            KppLanguageClient.Log($"kpp: search '{query}' failed: {e.Message}");
            return;
        }

        if (answer is not JArray symbols)
            return;
        KppLanguageClient.Log($"kpp: search '{query}': {symbols.Count} names");
        var options = new PatternMatcherCreationOptions(
            CultureInfo.InvariantCulture,
            PatternMatcherCreationFlags.AllowFuzzyMatching | PatternMatcherCreationFlags.AllowSimpleSubstringMatching | PatternMatcherCreationFlags.IncludeMatchedSpans);
        IPatternMatcher matcher = this.patternMatchers.CreatePatternMatcher(query, options);
        foreach (JToken symbol in symbols)
        {
            cancellationToken.ThrowIfCancellationRequested();
            searchCallback.AddItem(new SymbolResult(symbol, matcher));
        }
    }
}

/// <summary>
/// A name the server found: a SymbolInformation of the protocol.
/// </summary>
internal sealed class SymbolResult : CodeSearchResult
{
    public SymbolResult(JToken symbol, IPatternMatcher matcher)
        : this(symbol, (string)symbol["name"]!, GoToDeclaration.PathOf((string)symbol["location"]!["uri"]!), matcher)
    {
    }

    private SymbolResult(JToken symbol, string name, string file, IPatternMatcher matcher)
        : base(SymbolViewFactory.Instance, TypeOf((int)symbol["kind"]!), name, (string?)symbol["containerName"] ?? string.Empty,
               new[] { matcher.TryMatch(name) ?? new PatternMatch(PatternMatchKind.Fuzzy, punctuationStripped: false, isCaseSensitive: false) },
               file, file, 0, SearchResultFlags.Default, "kpp")
    {
        this.Name = name;
        this.Container = (string?)symbol["containerName"] ?? string.Empty;
        this.File = file;
        this.Kind = (int)symbol["kind"]!;
        JToken range = symbol["location"]!["range"]!;
        this.Line = (int)range["start"]!["line"]!;
        this.Column = (int)range["start"]!["character"]!;
        this.EndLine = (int)range["end"]!["line"]!;
        this.EndColumn = (int)range["end"]!["character"]!;
    }

    public string Name { get; }

    public string Container { get; }

    public string File { get; }

    /// <summary>
    /// The protocol's SymbolKind.
    /// </summary>
    public int Kind { get; }

    public int Line { get; }

    public int Column { get; }

    public int EndLine { get; }

    public int EndColumn { get; }

    /// <summary>
    /// The window's filters (types, members) go by it.
    /// </summary>
    private static string TypeOf(int kind) => kind switch
    {
        3 => CodeSearchResultType.Module,
        5 => CodeSearchResultType.Class,
        6 or 9 or 12 => CodeSearchResultType.Method,
        8 or 13 => CodeSearchResultType.Field,
        10 => CodeSearchResultType.Enum,
        14 => CodeSearchResultType.Constant,
        22 => CodeSearchResultType.EnumItem,
        23 => CodeSearchResultType.Structure,
        _ => CodeSearchResultType.OtherSymbol,
    };
}

internal sealed class SymbolViewFactory : ISearchResultViewFactory
{
    public static readonly SymbolViewFactory Instance = new();

    public SearchResultViewBase CreateSearchResultView(SearchResult searchResult) => new SymbolView((SymbolResult)searchResult);

    public Task<IReadOnlyList<SearchResultPreviewPanelBase>> GetPreviewPanelsAsync(SearchResult searchResult, SearchResultViewBase searchResultView) =>
        Task.FromResult<IReadOnlyList<SearchResultPreviewPanelBase>>(new[] { new SymbolPreview((SymbolResult)searchResult) });
}

/// <summary>
/// A name's line in the window: its icon, itself with the matched letters marked, what it is in, its file and line.
/// </summary>
internal sealed class SymbolView : CodeSearchResultViewBase
{
    private readonly SymbolResult symbol;

    public SymbolView(SymbolResult symbol)
        : base(new HighlightedText(symbol.Name, symbol.PatternMatches.SelectMany(match => match.MatchedSpans).ToArray()), new HighlightedText(Place(symbol)),
               string.Empty, SearchResultViewFlags.Default, IconOf(symbol.Kind), default, string.Empty)
    {
        this.symbol = symbol;
    }

    private static string Place(SymbolResult symbol)
    {
        string place = $"{Path.GetFileName(symbol.File)}:{symbol.Line + 1}";
        return symbol.Container.Length == 0 ? place : $"{symbol.Container}, {place}";
    }

    public override void Invoke(CancellationToken cancellationToken)
    {
#pragma warning disable VSSDK007 // The window closes at once; a file that does not open is said on the status bar.
        ThreadHelper.JoinableTaskFactory.RunAsync(() => GoToDeclaration.OpenAsync(this.symbol.File, this.symbol.Line, this.symbol.Column, "kpp: search"))
            .FileAndForget("kpp/SymbolSearch");
#pragma warning restore VSSDK007
    }

    internal static ImageId IconOf(int kind)
    {
        ImageMoniker moniker = kind switch
        {
            3 => KnownMonikers.Namespace,
            5 => KnownMonikers.ClassPublic,
            6 or 9 or 12 => KnownMonikers.MethodPublic,
            10 => KnownMonikers.EnumerationPublic,
            14 => KnownMonikers.ConstantPublic,
            22 => KnownMonikers.EnumerationItemPublic,
            23 => KnownMonikers.StructurePublic,
            _ => KnownMonikers.FieldPublic,
        };
        return new ImageId(moniker.Guid, moniker.Id);
    }
}

/// <summary>
/// The code around the name, beside the list.
/// </summary>
internal sealed class SymbolPreview : SearchResultPreviewPanelBase
{
    public SymbolPreview(SymbolResult symbol)
        : base(Path.GetFileName(symbol.File), SymbolView.IconOf(symbol.Kind))
    {
        var location = new TextDocumentLocation(new Uri(symbol.File), Guid.Empty, symbol.Line, symbol.Column, symbol.EndLine, symbol.EndColumn);
        this.UserInterface = new CodeEditorModel("kpp/SymbolPreview", new AsyncLazy<TextDocumentLocation>(() => Task.FromResult(location), ThreadHelper.JoinableTaskFactory), isEditable: true);
    }

    public override UIBaseModel UserInterface { get; }
}
