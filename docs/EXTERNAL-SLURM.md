# External compute over SSH and Slurm

The OSP CLI connects to a Slurm cluster through the user's existing OpenSSH configuration. It stages a batch script and explicitly named files in a per-job directory on shared storage. Slurm schedules the calculation on compute nodes. The OSP coordinator and its Docker workers continue to handle OSP pool jobs.

## Configure the connection

1. Set up the cluster account and SSH authentication using the site's instructions. For Purdue Anvil, confirm your resource allocation and follow the [Purdue Anvil getting-started guide](https://docs.rcac.purdue.edu/userguides/anvil/getting-started/). A site can require interactive setup before key-backed, noninteractive commands work.
2. Add a host alias to your user SSH configuration. For example, replace `x-your-user` with the cluster username assigned to you.

   ```sshconfig
   Host osp-anvil
       HostName anvil.rcac.purdue.edu
       User x-your-user
   ```

3. Verify the hostname and fingerprint with the site and complete the initial SSH login. OSP uses `BatchMode=yes` and `StrictHostKeyChecking=yes`. It relies on a working `ssh` and `scp` on the local `PATH`.
4. Resolve a job root on shared storage that is visible on both the login and compute nodes. Pass its absolute path, such as a directory under your cluster scratch space. Check your actual allocation account and partition with the site before submitting. [Anvil job submission](https://docs.rcac.purdue.edu/userguides/anvil/jobs/)

```sh
osp_cli --slurm-probe osp-anvil
```

The probe checks for Slurm commands. Its success confirms SSH access and command availability. Allocation, partition, and engine availability are established when preparing and running a job.

## Stage and submit

Write a batch script with a shebang, any site-specific module or environment setup, and the calculation command. Here is a minimal smoke script to save as `smoke.sh`.

```sh
#!/bin/sh
set -eu
hostname
printf '%s\n' 'OSP Slurm smoke job completed' > result.txt
```

Use a fresh job key for each submission. The account and wall time in minutes are required. The optional partition and CPU count override those settings in the script. Site-specific memory, GPU, and node settings can be specified using `#SBATCH` directives. OSP supplies the job name, working directory, and stdout/stderr filenames for an ordinary single-cluster batch job.

```sh
osp_cli --slurm-submit osp-anvil /scratch/user/osp smoke-01 smoke.sh \
  --account your-allocation --partition shared --time 5 --cpus 1
```

Use one `--input FILE` for each local input file. Input basenames must be unique and use letters, digits, periods, underscores, or hyphens, beginning with a letter or digit. The job directory is `ROOT/osp-KEY`. It contains `job.sh`, the staged inputs, a `job.id` receipt after submission, and logs named `slurm-JOBID.out` and `slurm-JOBID.err`. The script can use relative paths for staged inputs. For example, an xTB batch script can run `xtb input.xyz --gfn 2` after loading the cluster's xTB environment.

## Check status and retrieve outputs

```sh
osp_cli --slurm-status osp-anvil /scratch/user/osp smoke-01
mkdir -p results
osp_cli --slurm-fetch osp-anvil /scratch/user/osp smoke-01 result.txt results
# To request cancellation of a queued or running job
osp_cli --slurm-cancel osp-anvil /scratch/user/osp smoke-01
```

Commands print a JSON result on success. Status checks the live queue first, then the accounting record. When accounting is available, it reports the scheduler exit code, elapsed seconds, and allocated CPU count. A job absent from both sources is reported as `UNKNOWN`. The billing record comes from the site. Retrieve one file at a time into an existing local directory. Existing local files are preserved.

A submission reserves the workspace before staging and creates a receipt after Slurm returns a job ID. A reused key fails at reservation. If a connection drops around submission, check `--slurm-status` and look for the job name `osp-KEY` in your scheduler account before trying a new key. OSP leaves the remote directory available for diagnosis and retrieval.

The connector has offline tests for the submission, status, cancellation, and transfer paths. Test scheduler permissions and engine setup with a small job on the intended allocation before sending benchmarks. For the local-to-ACCESS comparison, keep the calculation inputs and workflow version matched and record the site's billed units alongside elapsed time and scientific outcomes.
