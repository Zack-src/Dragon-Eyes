const logFailure = async (response) => {
    console.error(response.status, await response.json());
};

export function check(response) {
    logFailure(response);
}
