/* Copyright (c) 2026 Horizon */
#include "FrameGraphInternal.h"
#include <stdio.h>

namespace hz
{
static void HtmlName(FILE* File, const char* Name)
{
    for (const char* C = Name; C && *C; ++C)
    {
        switch (*C)
        {
        case '&':
            fputs("&amp;", File);
            break;
        case '<':
            fputs("&lt;", File);
            break;
        case '>':
            fputs("&gt;", File);
            break;
        default:
            fputc(*C, File);
            break;
        }
    }
}

static const char* StateName(ResourceState State)
{
    if (State & RESOURCE_STATE_SHADER_RESOURCE)
    {
        return State & RESOURCE_STATE_INDIRECT_ARGUMENT ? "SRV + indirect" : "SRV";
    }
    switch (State)
    {
    case RESOURCE_STATE_UNORDERED_ACCESS:
        return "UAV";
    case RESOURCE_STATE_RENDER_TARGET:
        return "RTV";
    case RESOURCE_STATE_DEPTH_WRITE:
        return "Depth write";
    case RESOURCE_STATE_DEPTH_READ:
        return "Depth read";
    case RESOURCE_STATE_INDIRECT_ARGUMENT:
        return "Indirect";
    case RESOURCE_STATE_COPY_SOURCE:
        return "Copy source";
    case RESOURCE_STATE_COPY_DEST:
        return "Copy destination";
    case RESOURCE_STATE_UNDEFINED:
        return "Manual";
    default:
        return "Other";
    }
}

static void DumpLifetimes(FILE* File, const FrameGraphData& Graph)
{
    fputs("<h2>Resource lifetimes</h2><table><tr><th>Resource<th>Backing<th>First &ndash; last<th>Pass timeline", File);
    const double Step = Graph.Passes.Empty() ? 0 : 100.0 / Graph.Passes.Size();
    for (uint32_t I = 0; I < Graph.Resources.Size(); ++I)
    {
        const GraphResource& Resource = Graph.Resources[I];
        if (Resource.FirstUse == UINT32_MAX)
        {
            continue;
        }
        fprintf(File, "<tr id=r%u><td>%c%u &nbsp;", I, Resource.IsBuffer() ? 'B' : 'T', I);
        HtmlName(File, Resource.IsBuffer() ? Resource.Buffer.Name : Resource.Texture.Name);
        if (Resource.IsBuffer())
        {
            fprintf(File, " <small>%llu B</small>",
                    (unsigned long long)(Resource.ExternalBuffer ? Resource.ExternalBuffer->GetSize() : Resource.Buffer.Size));
        }
        else
        {
            fprintf(File, " <small>%u &times; %u</small>", Resource.Texture.Width, Resource.Texture.Height);
        }
        if (Resource.ExternalBuffer || Resource.ExternalTexture)
        {
            fputs("<td>Imported", File);
        }
        else if (Resource.Kind == GraphKind::History || Resource.Kind == GraphKind::Previous)
        {
            fprintf(File, "<td>History %u / %s", Resource.Physical, Resource.Kind == GraphKind::Previous ? "previous" : "current");
        }
        else
        {
            fprintf(File, "<td>%s %u", Resource.IsBuffer() ? "Buffer" : "Texture", Resource.Physical);
            if (Graph.HeapIndex(Resource) != UINT32_MAX)
            {
                fprintf(File, " / heap %u", Graph.HeapIndex(Resource));
            }
        }
        fprintf(File,
                "<td><a href=#p%u>%u</a> &ndash; <a href=#p%u>%u</a><td class=track><div style='margin-left:%.3f%%;width:%.3f%%'></div>",
                Resource.FirstUse, Resource.FirstUse, Resource.LastUse, Resource.LastUse, Step * Resource.FirstUse,
                Step * (Resource.LastUse + 1 - Resource.FirstUse));
    }
    fputs("</table>", File);
}

bool FrameGraph::Dump(const char* Path) const
{
    if (!Data->Compiled || !Path)
    {
        return false;
    }
    FILE* File = nullptr;
#if defined(_WINDOWS)
    fopen_s(&File, Path, "wb");
#else
    File = fopen(Path, "wb");
#endif
    if (!File)
    {
        LOGF(Error, "Cannot open frame graph dump '%s'", Path);
        return false;
    }
    fputs(R"HTML(<!doctype html><html lang=en><meta charset=utf-8><title>Horizon FrameGraph</title>
<style>
body{background:#101721;color:#e7edf6;font:14px system-ui;margin:3vw}h1,h2{font-weight:600}
h2{margin-top:2em}table{width:100%;border-collapse:collapse}th,td{text-align:left;padding:7px 12px;border-bottom:1px solid #2b3545}
th{background:#1c2838;position:sticky;top:0}small,.off{color:#91a1b7}
tr:hover,tr:target{background:#263d50}tr{scroll-margin-top:44px}
.track{width:42%}.track div{background:#55c8bc;border-radius:2px;height:11px}
a{color:#91caff;text-decoration:none}a:hover{text-decoration:underline}
input{background:#1c2838;border:1px solid #475972;color:white;padding:10px;width:22em}
em{color:#f3b96c;font-style:normal}b{color:#55c8bc}td{vertical-align:top}
</style><h1>Horizon &nbsp; / &nbsp; FrameGraph</h1>)HTML",
          File);
    uint32_t Live = 0;
    for (const FrameGraphPassEntry* Pass : Data->Passes)
    {
        Live += Pass->Live;
    }
    fprintf(File, "<p>%u &times; %u &nbsp; &middot; &nbsp; %u live passes &nbsp; &middot; &nbsp; %u culled</p>", Data->Width, Data->Height,
            Live, Data->Passes.Size() - Live);
    fputs("<input type=search aria-label=Filter placeholder='Filter by pass or resource' id=filter>"
          "<h2>Execution order</h2><table><tr><th>Pass<th>Queue<th>Resource versions and dependencies<th>Planned transitions</tr>",
          File);
    for (const FrameGraphPassEntry* Pass : Data->Passes)
    {
        fprintf(File, "<tr id=p%u class=%s><td>%u &nbsp;", Pass->Index, Pass->Live ? "on" : "off", Pass->Index);
        HtmlName(File, Pass->Name);
        if (!Pass->Live)
        {
            fputs("<td colspan=3>Culled", File);
            continue;
        }
        fputs(Pass->Index == Data->AsyncPass ? "<td><b>Compute</b>" : "<td>Graphics", File);
        if (Pass->Index == Data->AsyncJoin)
        {
            fputs("<br><em>Wait for compute</em>", File);
        }
        fputs("<td>", File);
        for (const GraphDependency* Edge = Pass->Dependencies; Edge; Edge = Edge->Next)
        {
            fprintf(File, "After <a href=#p%u>pass %u</a><br>", Edge->Producer->Index, Edge->Producer->Index);
        }
        for (const GraphUse* Use = Pass->Uses; Use; Use = Use->Next)
        {
            const GraphResource& Resource = Data->Resources[Use->Index];
            fprintf(File, "%s <a href=#r%u>%c%u ",
                    Use->Access == GraphAccess::Read    ? "Read"
                    : Use->Access == GraphAccess::Write ? "Write"
                                                        : "Modify",
                    Use->Index, Resource.IsBuffer() ? 'B' : 'T', Use->Index);
            HtmlName(File, Resource.IsBuffer() ? Resource.Buffer.Name : Resource.Texture.Name);
            fprintf(File, " v%u</a> &nbsp; %s", Use->Version, StateName(Use->State));
            if (Use->Producer)
            {
                fprintf(File, " &larr; <a href=#p%u>pass %u</a>", Use->Producer->Index, Use->Producer->Index);
            }
            fputs("<br>", File);
        }
        fputs("<td>", File);
        for (const GraphUse* Use = Pass->Barriers; Use; Use = Use->NextBarrier)
        {
            fprintf(File, "%c%u &nbsp; %s%s<br>", Data->Resources[Use->Index].IsBuffer() ? 'B' : 'T', Use->Index,
                    Use->Activate ? "<em>Alias</em> " : "", StateName(Use->State));
        }
    }
    fputs("</table>", File);
    DumpLifetimes(File, *Data);
    fputs(R"HTML(<script>
const search=document.getElementById('filter');
function apply(){for(const row of document.querySelectorAll('tr[id]')) row.hidden=!row.textContent.toLowerCase().includes(search.value.toLowerCase())}
search.oninput=apply;
document.addEventListener('click',e=>{if(e.target.closest('a')){search.value='';apply()}});
</script></html>)HTML",
          File);
    const bool Written = !ferror(File);
    if (fclose(File) != 0 || !Written)
    {
        LOGF(Error, "Failed to write frame graph dump '%s'", Path);
        return false;
    }
    return true;
}
} // namespace hz
