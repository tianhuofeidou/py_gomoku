package com.example.gomoku.theme

import androidx.compose.material3.MaterialTheme
import androidx.compose.material3.darkColorScheme
import androidx.compose.material3.lightColorScheme
import androidx.compose.runtime.Composable
import androidx.compose.ui.graphics.Color
import androidx.compose.ui.text.font.FontWeight
import androidx.compose.ui.unit.sp

private val DayPalette = lightColorScheme(
    primary = Color(0xFF704A2A),
    onPrimary = Color.White,
    secondary = Color(0xFF7C6A60),
    tertiary = Color(0xFF6A4B14),
    tertiaryContainer = Color(0xFFF3D999),
    onTertiaryContainer = Color(0xFF6A4B14),
    background = Color(0xFFFCF9F5),
    onBackground = Color(0xFF3B2E28),
    surface = Color.White,
    onSurface = Color(0xFF3B2E28),
    surfaceVariant = Color(0xFFF1E4DE),
    onSurfaceVariant = Color(0xFF7C6A60),
    outline = Color(0xFFE6D7CF),
)

private val NightPalette = darkColorScheme(
    primary = Color(0xFFD9A76A),
    onPrimary = Color(0xFF2C2622),
    secondary = Color(0xFFA99B92),
    tertiary = Color(0xFFF0CF82),
    tertiaryContainer = Color(0xFF4B3D21),
    onTertiaryContainer = Color(0xFFF0CF82),
    background = Color(0xFF1E1A17),
    onBackground = Color(0xFFF2ECE6),
    surface = Color(0xFF25201D),
    onSurface = Color(0xFFF2ECE6),
    surfaceVariant = Color(0xFF2C2622),
    onSurfaceVariant = Color(0xFFA99B92),
    outline = Color(0xFF3D3530),
)

@Composable
fun GomokuTheme(darkTheme: Boolean = false, dynamicColor: Boolean = false, content: @Composable () -> Unit) {
    MaterialTheme(
        colorScheme = if (darkTheme) NightPalette else DayPalette,
        typography = Typography.copy(
            titleLarge = Typography.titleLarge.copy(fontSize = 22.sp, fontWeight = FontWeight.Bold, letterSpacing = 0.5.sp),
            headlineSmall = Typography.headlineSmall.copy(fontSize = 25.sp, fontWeight = FontWeight.Bold),
            labelLarge = Typography.labelLarge.copy(fontSize = 15.sp, letterSpacing = 0.sp),
        ),
        content = content,
    )
}
