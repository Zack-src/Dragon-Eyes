import type {Route} from "./routes.ts";

export interface Row {
    id: number;
}

export const empty = (route?: Route): Row[] => (route ? [] : []);
