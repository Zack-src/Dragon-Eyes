import { memo } from "react";
import { useTheme } from "./theme.js";

const MONTHS = { fr: ["janv."], en: ["Jan"] };

export function Chart({ language }) {
    const Bars = memo(({ width }) => {
        const theme = useTheme();
        return <g width={width} fill={theme.color} />;
    });
    return (
        <svg>
            <Bars width={1} />
            {MONTHS[language].map((month, i) => (
                <text key={i}>{month}</text>
            ))}
        </svg>
    );
}
