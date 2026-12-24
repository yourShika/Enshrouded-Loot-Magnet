<#
.SYNOPSIS
  A second writer of loot_exclusions.json in C#, with the rule of the launcher (analysis contract 5.1 rule 5):
  lock file without sharing and deleted on close, read again, apply the own change, revision + 1, replace.
  Written on its own, so that exclusion_test.cpp does not only test itself.
#>
param([Parameter(Mandatory)][string]$File, [int]$Changes, [int]$Writer)
$ErrorActionPreference = "Stop"
Add-Type -ReferencedAssemblies System.Web.Extensions -TypeDefinition @'
using System;
using System.Collections;
using System.Collections.Generic;
using System.ComponentModel;
using System.IO;
using System.Runtime.InteropServices;
using System.Text;
using System.Threading;
using System.Web.Script.Serialization;

public static class ExclusionWriter
{
    [DllImport("kernel32.dll", CharSet = CharSet.Unicode, SetLastError = true)]
    static extern bool MoveFileExW(string from, string to, int flags);

    static void Write(string path, byte[] data)
    {
        using (FileStream stream = new FileStream(path + ".tmp", FileMode.Create, FileAccess.Write, FileShare.None))
        {
            stream.Write(data, 0, data.Length);
            stream.Flush(true);
        }
        for (int attempt = 0; !MoveFileExW(path + ".tmp", path, 9); ++attempt)
        {
            if (attempt == 20)
                throw new Win32Exception();
            Thread.Sleep(10);
        }
    }

    static FileStream Lock(string path)
    {
        try { return new FileStream(path, FileMode.OpenOrCreate, FileAccess.ReadWrite, FileShare.None, 1, FileOptions.DeleteOnClose); }
        catch (IOException) { return null; }
        catch (UnauthorizedAccessException) { return null; }
    }

    public static void Run(string file, int changes, int writer)
    {
        JavaScriptSerializer json = new JavaScriptSerializer();
        for (int i = 0; i < changes; ++i)
        {
            FileStream held;
            while ((held = Lock(file + ".lock")) == null)
                Thread.Sleep(1);
            using (held)
            {
                Dictionary<string, object> root = File.Exists(file)
                    ? json.Deserialize<Dictionary<string, object>>(File.ReadAllText(file, Encoding.UTF8))
                    : new Dictionary<string, object> { { "schema", 1 }, { "revision", 0 }, { "items", new ArrayList() } };
                ArrayList items = new ArrayList((ICollection)root["items"]);
                Dictionary<string, object> item = new Dictionary<string, object>();
                item["id"] = "0x" + (writer * 0x10000 + i).ToString("X8");
                item["name"] = "C# " + i;
                items.Add(item);
                root["items"] = items;
                root["revision"] = (int)root["revision"] + 1;
                byte[] data = new UTF8Encoding(false).GetBytes(json.Serialize(root));
                Write(file, data);
                Write(file + ".bak", data);
            }
        }
    }
}
'@
[ExclusionWriter]::Run($File, $Changes, $Writer)
