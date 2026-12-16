# Check the actual patched translator assembly without requiring game shaders.
# Run with PowerShell on .NET 10 or later after building the translator in Release.
$ErrorActionPreference = 'Stop'
$dll = Join-Path $PSScriptRoot '../../third_party/fefw-recomp/tools/shaders/build/bin/Release/net10.0/Ryujinx.Graphics.Shader.dll'
$assembly = [Reflection.Assembly]::LoadFrom((Resolve-Path $dll).Path)
$ir = 'Ryujinx.Graphics.Shader.IntermediateRepresentation'
$operand = $assembly.GetType("$ir.Operand", $true)
$operation = $assembly.GetType("$ir.Operation", $true)
$instruction = $assembly.GetType("$ir.Instruction", $true)
$local = [Enum]::Parse($assembly.GetType("$ir.OperandType", $true), 'LocalVariable')
$optimizer = $assembly.GetType('Ryujinx.Graphics.Shader.Translation.Optimizations.Optimizer', $true)
$blockType = $assembly.GetType("$ir.BasicBlock", $true)
$ctor = $operation.GetConstructor([type[]]@($instruction, $operand, $operand.MakeArrayType()))
function New-TestOperation($name, $dest, $source) {
    $values = [Array]::CreateInstance($operand, 1)
    $values.SetValue($source, 0)
    $ctor.Invoke([object[]]@([Enum]::Parse($instruction, $name), $dest, $values))
}
$failures = @()
foreach ($op in 'AtomicAdd', 'AtomicCompareAndSwap', 'AtomicOr', 'ImageAtomic', 'Call', 'Copy') {
    $block = [Activator]::CreateInstance($blockType)
    $inputValue = [Activator]::CreateInstance($operand, @($local))
    $argument = [Activator]::CreateInstance($operand, @($local))
    $result = [Activator]::CreateInstance($operand, @($local))
    $dead = [Activator]::CreateInstance($operand, @($local))
    $constant = [Activator]::CreateInstance($operand, @([Enum]::Parse($local.GetType(), 'Constant'), 1))
    $null = $block.Operations.AddLast((New-TestOperation Copy $inputValue $constant))
    $null = $block.Operations.AddLast((New-TestOperation Copy $argument $inputValue))
    $effect = New-TestOperation $op $result $argument
    $null = $block.Operations.AddLast($effect)
    $consumer = $block.Operations.AddLast((New-TestOperation Copy $dead $result))
    $optimizer.GetMethod('RemoveNode').Invoke($null, @($block, $consumer))
    $live = $op -ne 'Copy'
    if ($argument.UseOps.Contains($effect) -ne $live -or $inputValue.UseOps.Count -ne [int]$live -or
        $result.UseOps.Count -ne 0 -or $block.Operations.Count -ne 3) { $failures += $op }
}
if ($failures.Count) { throw "Incorrect producer liveness after deleting an unused result for $failures" }
Write-Output 'PASS optimizer liveness (5 side effects and 1 pure operation)'

# Structured IR must preserve the trailing discard when folding nested ifs into an else-if.
$ast = 'Ryujinx.Graphics.Shader.StructuredIr'
$node = $assembly.GetType("$ast.IAstNode", $true)
$astOp = $assembly.GetType("$ast.AstOperation", $true)
$astBlock = $assembly.GetType("$ast.AstBlock", $true)
$astKind = $assembly.GetType("$ast.AstBlockType", $true)
$astOptimizer = $assembly.GetType("$ast.AstOptimizer", $true)
$privateStatic = [Reflection.BindingFlags]'Static,NonPublic'
function New-AstOperation($name) {
    $values = [Array]::CreateInstance($node, 0)
    $astOp.GetConstructor([type[]]@($instruction, $node.MakeArrayType())).Invoke(
        [object[]]@([Enum]::Parse($instruction, $name), $values))
}
foreach ($name in 'AtomicMinU32', 'AtomicMaxS32', 'AtomicAdd', 'AtomicCompareAndSwap', 'ImageAtomic', 'Call') {
    $effect = New-AstOperation $name
    if (!$astOptimizer.GetMethod('HasSideEffects', $privateStatic).Invoke($null, @($effect)) -or
        $astOptimizer.GetMethod('CanPropagate', $privateStatic).Invoke($null, @($effect))) {
        throw "$name could disappear or execute twice"
    }
}
function New-TestAstBlock($kind, $condition) {
    # AstBlock is enumerable, so return the object itself even for an empty block.
    return ,$astBlock.GetConstructors()[0].Invoke([object[]]@([Enum]::Parse($astKind, $kind), $condition))
}
$condition = [Activator]::CreateInstance($assembly.GetType("$ast.AstOperand", $true), @($local, 0))
$main = New-TestAstBlock Main $null
$first = New-TestAstBlock If $condition
$branch = New-TestAstBlock Else $null
$second = New-TestAstBlock If $condition
$last = New-TestAstBlock Else $null
$main.Add($first)
$main.Add($branch)
$first.Add((New-AstOperation Return))
$branch.Add($second)
$branch.Add($last)
$second.Add((New-AstOperation AtomicMaxS32))
$last.Add((New-AstOperation Discard))
$astOptimizer.GetMethod('RemoveEmptyBlocks', $privateStatic).Invoke($null, (,$main))
if ($main.Count -ne 3 -or $second.Type.ToString() -ne 'ElseIf' -or
    $main.Last.First.Inst.ToString() -ne 'Discard' -or $second.First.Inst.ToString() -ne 'AtomicMaxS32') {
    throw 'Conditional side effects changed during AST optimization'
}
Write-Output 'PASS AST atomic propagation guards and conditional discard'
