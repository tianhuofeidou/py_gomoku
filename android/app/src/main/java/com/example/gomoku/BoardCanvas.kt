package com.example.gomoku

import androidx.compose.foundation.Canvas
import androidx.compose.foundation.background
import androidx.compose.foundation.gestures.detectTapGestures
import androidx.compose.foundation.layout.Box
import androidx.compose.foundation.layout.aspectRatio
import androidx.compose.foundation.layout.fillMaxSize
import androidx.compose.foundation.shape.RoundedCornerShape
import androidx.compose.runtime.Composable
import androidx.compose.runtime.getValue
import androidx.compose.runtime.rememberUpdatedState
import androidx.compose.ui.Modifier
import androidx.compose.ui.draw.clip
import androidx.compose.ui.geometry.Offset
import androidx.compose.ui.graphics.Brush
import androidx.compose.ui.graphics.Color
import androidx.compose.ui.graphics.PathEffect
import androidx.compose.ui.graphics.drawscope.Stroke
import androidx.compose.ui.graphics.nativeCanvas
import androidx.compose.ui.input.pointer.pointerInput
import androidx.compose.ui.unit.dp
import kotlin.math.roundToInt

@Composable
fun BoardCanvas(
    board: List<Int>,
    moves: List<Move>,
    suggestion: Move?,
    enabled: Boolean,
    dark: Boolean,
    onTap: (Int, Int) -> Unit,
    modifier: Modifier = Modifier,
    showNumbers: Boolean = false,
    boardTheme: String = "wood",
    showCoords: Boolean = false,
) {
    val tap by rememberUpdatedState(onTap)
    val (wood, line) = when (boardTheme) {
        "walnut" -> if (dark) listOf(Color(0xFF473326), Color(0xFF39271C)) to Color(0xFFD9BC9A)
            else listOf(Color(0xFFA87C56), Color(0xFF916744)) to Color(0xFF3F2816)
        "bamboo" -> if (dark) listOf(Color(0xFF334A3C), Color(0xFF283C30)) to Color(0xFFC0DEC8)
            else listOf(Color(0xFFCFE0C3), Color(0xFFBACFA9)) to Color(0xFF39523D)
        else -> if (dark) listOf(Color(0xFF634E38), Color(0xFF53402C)) to Color(0xFFE1C79D)
            else listOf(Color(0xFFDFC18B), Color(0xFFD5B378)) to Color(0xFF6E5535)
    }
    Box(
        modifier = modifier
            .aspectRatio(1f)
            .clip(RoundedCornerShape(12.dp))
            .background(Brush.linearGradient(wood))
            .then(if (enabled) Modifier.pointerInput(showCoords) {
                detectTapGestures { offset ->
                    val outer = if (showCoords) size.width * 0.045f else 0f
                    val inner = size.width - outer * 2f
                    val cell = inner / 15f
                    val pad = outer + cell / 2f
                    val c = ((offset.x - pad) / cell).roundToInt().coerceIn(0, 14)
                    val r = ((offset.y - pad) / cell).roundToInt().coerceIn(0, 14)
                    tap(r, c)
                }
            } else Modifier)
    ) {
        Canvas(Modifier.fillMaxSize()) {
            val outer = if (showCoords) size.width * 0.045f else 0f
            val inner = size.width - outer * 2f
            val cell = inner / 15f
            val pad = outer + cell / 2f
            val right = pad + 14 * cell
            val bottom = pad + 14 * cell
            for (i in 0 until 15) {
                val p = pad + i * cell
                drawLine(line.copy(alpha = .76f), Offset(pad, p), Offset(right, p), if (i == 0 || i == 14) 2.4f else 1.25f)
                drawLine(line.copy(alpha = .76f), Offset(p, pad), Offset(p, bottom), if (i == 0 || i == 14) 2.4f else 1.25f)
            }
            if (showCoords) {
                val coordPaint = android.graphics.Paint(android.graphics.Paint.ANTI_ALIAS_FLAG).apply {
                    color = android.graphics.Color.argb(
                        195,
                        (line.red * 255).roundToInt(),
                        (line.green * 255).roundToInt(),
                        (line.blue * 255).roundToInt(),
                    )
                    textAlign = android.graphics.Paint.Align.CENTER
                    textSize = (cell * 0.34f).coerceAtLeast(16f)
                    typeface = android.graphics.Typeface.create("sans-serif-medium", android.graphics.Typeface.NORMAL)
                }
                val baselineOffset = -(coordPaint.ascent() + coordPaint.descent()) / 2f
                val leftX = outer * 0.56f
                val bottomY = size.height - outer * 0.45f
                for (i in 0 until 15) {
                    val p = pad + i * cell
                    drawContext.canvas.nativeCanvas.drawText((15 - i).toString(), leftX, p + baselineOffset, coordPaint)
                    drawContext.canvas.nativeCanvas.drawText(('A' + i).toString(), p, bottomY + baselineOffset, coordPaint)
                }
            }
            for ((r, c) in listOf(3 to 3, 3 to 11, 7 to 7, 11 to 3, 11 to 11)) {
                drawCircle(line, cell * .075f, Offset(pad + c * cell, pad + r * cell))
            }
            for (index in board.indices) {
                val stone = board[index]
                if (stone == 0) continue
                val r = index / 15
                val c = index % 15
                val center = Offset(pad + c * cell, pad + r * cell)
                val radius = cell * .43f
                drawCircle(Color(0x55000000), radius, center + Offset(cell * .035f, cell * .06f))
                val colors = if (stone == 1) {
                    listOf(Color(0xFF777777), Color(0xFF252525), Color(0xFF050505))
                } else {
                    listOf(Color.White, Color(0xFFF1EEE8), Color(0xFFB9B5AE))
                }
                drawCircle(Brush.radialGradient(colors, center - Offset(radius * .3f, radius * .35f), radius * 1.55f), radius, center)
                if (stone == 2) drawCircle(Color(0x553B342A), radius, center, style = Stroke(cell * .025f))
                val moveNumber = moves.indexOfLast { it.r == r && it.c == c } + 1
                if (showNumbers && moveNumber > 0) {
                    val paint = android.graphics.Paint(android.graphics.Paint.ANTI_ALIAS_FLAG).apply {
                        color = if (stone == 1) android.graphics.Color.WHITE else android.graphics.Color.rgb(48, 41, 32)
                        textAlign = android.graphics.Paint.Align.CENTER
                        textSize = cell * if (moveNumber > 99) .24f else .28f
                        typeface = android.graphics.Typeface.create("sans-serif-medium", android.graphics.Typeface.NORMAL)
                    }
                    drawContext.canvas.nativeCanvas.drawText(
                        moveNumber.toString(), center.x, center.y - (paint.ascent() + paint.descent()) / 2f, paint,
                    )
                } else if (moveNumber > 0 && moveNumber == moves.size) {
                    drawCircle(Color(0xFFE85C41), cell * .105f, center)
                }
            }
            if (suggestion != null && suggestion.r in 0..14 && suggestion.c in 0..14) {
                val center = Offset(pad + suggestion.c * cell, pad + suggestion.r * cell)
                val highlight = Color(0xE0E85C41)
                drawCircle(highlight, cell * .40f, center, style = Stroke(
                    width = cell * .075f,
                    pathEffect = PathEffect.dashPathEffect(floatArrayOf(cell * .18f, cell * .10f)),
                ))
                drawCircle(highlight, cell * .11f, center)
            }
        }
    }
}
