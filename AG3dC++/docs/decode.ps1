 = [IO.File]::ReadAllText('F:\AG3D\AG3dC++\docs\b64_report.txt')  
 = .Trim()  
[IO.File]::WriteAllText('F:\AG3D\AG3dC++\docs\REVIEW_v22_c16.md', [Text.Encoding]::UTF8.GetString([Convert]::FromBase64String()), [Text.Encoding]::UTF8)  
'Done' 
